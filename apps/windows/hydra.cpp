// SPDX-License-Identifier: AGPL-3.0-only
#include "hydra.hpp"
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <memory>
#include <stdexcept>
#include <utility>

namespace fw {
namespace hydra_detail {
constexpr size_t maxFrame = 4 * 1024 * 1024;
using Type = Packet::Type;
void ensure(bool ok) { if (!ok) throw Type::closed; }

// One asynchronous operation is outstanding at a time. The request and the
// upgraded socket each hold their own context until HANDLE_CLOSING. This keeps
// buffers alive even when the observer is stopped with a receive pending.
struct Operation {
    Handle done{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    DWORD status = 0;
    WINHTTP_WEB_SOCKET_STATUS received{};
    std::array<BYTE, 16384> buffer{};
};
using Owner = std::shared_ptr<Operation>;

void CALLBACK completed(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length) {
    if (!context) return;
    auto* owner = reinterpret_cast<Owner*>(context);
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        delete owner;
        return;
    }
    if (status != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE &&
        status != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE &&
        status != WINHTTP_CALLBACK_STATUS_REQUEST_ERROR &&
        status != WINHTTP_CALLBACK_STATUS_READ_COMPLETE &&
        status != WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE) return;
    auto& op = **owner;
    op.status = status;
    if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE && info && length >= sizeof(op.received)) {
        op.received = *static_cast<WINHTTP_WEB_SOCKET_STATUS*>(info);
    }
    SetEvent(op.done.get());
}

struct Internet {
    HINTERNET handle;
    explicit Internet(HINTERNET h) : handle(h) { ensure(h != nullptr); }
    Internet(const Internet&) = delete;
    ~Internet() { WinHttpCloseHandle(handle); }
    operator HINTERNET() const { return handle; }
};

void wait(HANDLE cancel, const Owner& op, DWORD expected) {
    HANDLE signals[] = {cancel, op->done.get()};
    ensure(WaitForMultipleObjects(2, signals, FALSE, 6000) == WAIT_OBJECT_0 + 1 && op->status == expected);
}

void send(HINTERNET ws, HANDLE cancel, const Owner& op, std::string_view content) {
    ensure(content.size() < op->buffer.size());
    std::copy(content.begin(), content.end(), op->buffer.begin());
    const auto status = WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
        op->buffer.data(), static_cast<DWORD>(content.size()));
    ensure(status == NO_ERROR || status == ERROR_IO_PENDING);
    wait(cancel, op, WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE);
}

Packet receive(HINTERNET ws, HANDLE cancel, const Owner& op, unsigned id) {
    Packet packet{id, Type::text, {}, {}};
    for (;;) {
        op->received = {};
        const auto status = WinHttpWebSocketReceive(ws, op->buffer.data(),
            static_cast<DWORD>(op->buffer.size()), nullptr, nullptr);
        ensure(status == NO_ERROR || status == ERROR_IO_PENDING);
        wait(cancel, op, WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
        const auto type = op->received.eBufferType;
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            USHORT code{};
            DWORD count{};
            BYTE reason[128]{};
            WinHttpWebSocketQueryCloseStatus(ws, &code, reason, sizeof(reason), &count);
            throw code == 4000 ? Type::changed : Type::closed;
        }
        const auto length = op->received.dwBytesTransferred;
        if (length > op->buffer.size() || packet.bytes.size() + length > maxFrame) throw Type::invalid;
        packet.bytes.insert(packet.bytes.end(), op->buffer.begin(), op->buffer.begin() + length);
        if (type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
            if (packet.bytes.size() > 65536) throw Type::invalid;
            packet.type = Type::binary;
            return packet;
        }
        if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
            const char* raw = reinterpret_cast<const char*>(packet.bytes.data());
            const int n = static_cast<int>(packet.bytes.size());
            int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw, n, nullptr, 0);
            if (!chars) throw Type::invalid;
            packet.text.resize(chars);
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw, n, packet.text.data(), chars) != chars)
                throw Type::invalid;
            packet.bytes = {};
            return packet;
        }
    }
}
} // namespace hydra_detail
using namespace hydra_detail;

void Hydra::start(unsigned id, unsigned port, const std::wstring& code) {
    if (!id || !port || port > 65535 || !cancel.get() || (code.size() != 8 && code.size() != 9))
        throw std::invalid_argument("Hydra connection");
    std::string key;
    for (size_t i = 0; i < code.size(); ++i) {
        wchar_t c = code[i];
        if (i == 4 && code.size() == 9 ? (c != L' ' && c != L'-') :
            !((c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z')))
            throw std::invalid_argument("Hydra code");
        key += static_cast<char>(c);
    }
    stop();
    ResetEvent(cancel.get());
    worker = std::thread(&Hydra::observe, this, id, port, std::move(key));
}

void Hydra::stop() {
    if (worker.joinable()) {
        SetEvent(cancel.get());
        worker.join();
    }
    take();
}

std::deque<Packet> Hydra::take() {
    std::lock_guard lock(mutex);
    queued = 0;
    return std::exchange(packets, {});
}

void Hydra::push(Packet packet) {
    std::lock_guard lock(mutex);
    queued += packet.text.size() * sizeof(wchar_t) + packet.bytes.size();
    if (queued > 16 * 1024 * 1024 || packets.size() >= 256) {
        packets.clear();
        queued = 0;
        throw Type::closed;
    }
    packets.push_back(std::move(packet));
}

void Hydra::observe(unsigned id, unsigned port, std::string code) noexcept {
    Type ending = Type::closed;
    const auto initialized = RoInitialize(RO_INIT_MULTITHREADED);
    try {
        ensure(SUCCEEDED(initialized));
        Internet session(WinHttpOpen(L"FaderWeave/0.3", WINHTTP_ACCESS_TYPE_NO_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
        Internet connection(WinHttpConnect(session, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0));
        Internet request(WinHttpOpenRequest(connection, L"GET", L"/ws", nullptr, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
        DWORD blocked = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        ensure(WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &blocked, sizeof(blocked)));
        ensure(WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0));
        const DWORD flags = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES;
        ensure(WinHttpSetStatusCallback(request, completed, flags, 0) != WINHTTP_INVALID_STATUS_CALLBACK);
        auto setup = std::make_shared<Operation>();
        ensure(setup->done.get() != nullptr);
        auto requestOwner = std::make_unique<Owner>(setup);
        auto context = reinterpret_cast<DWORD_PTR>(requestOwner.get());
        ensure(WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)));
        requestOwner.release();
        ensure(WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, context));
        wait(cancel.get(), setup, WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
        ensure(WinHttpReceiveResponse(request, nullptr));
        wait(cancel.get(), setup, WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
        DWORD status{}, length = sizeof(status);
        ensure(WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, nullptr) && status == 101);

        auto op = std::make_shared<Operation>();
        ensure(op->done.get() != nullptr);
        auto socketOwner = std::make_unique<Owner>(op);
        Internet socket(WinHttpWebSocketCompleteUpgrade(request, reinterpret_cast<DWORD_PTR>(socketOwner.get())));
        socketOwner.release();
        send(socket, cancel.get(), op, "{\"t\":\"hello\",\"code\":\"" + code + "\"}");
        code.clear();
        auto auth = receive(socket, cancel.get(), op, id);
        if (auth.type != Type::text) throw Type::invalid;
        winrt::Windows::Data::Json::JsonObject reply;
        if (!winrt::Windows::Data::Json::JsonObject::TryParse(auth.text, reply) ||
            reply.GetNamedString(L"t", L"") != L"auth") throw Type::invalid;
        push(std::move(auth));
        if (!reply.GetNamedBoolean(L"ok", false)) throw Type::closed;
        send(socket, cancel.get(), op, R"({"t":"meters","on":true})");
        for (;;) push(receive(socket, cancel.get(), op, id));
    } catch (Type result) { ending = result; }
      catch (...) { ending = Type::invalid; }
    if (SUCCEEDED(initialized)) RoUninitialize();
    try { push({id, ending, {}, {}}); } catch (...) {}
}
} // namespace fw
