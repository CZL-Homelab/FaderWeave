// SPDX-License-Identifier: AGPL-3.0-only
#include "remote.hpp"
#include <winrt/Windows.Data.Json.h>

namespace fw::desktop {
namespace {
constexpr std::size_t maxBytes = 32 * 1024, maxMessages = 32;

bool object(std::wstring_view text) {
    // Attachment notifications are host-only. Reject embedded line breaks
    // and NULs before passing strings between Win32 and WebView2.
    if (text.empty() || text.find_first_of(L"\r\n\0",0,3) != text.npos) return false;
    winrt::Windows::Data::Json::JsonObject json{nullptr};
    return winrt::Windows::Data::Json::JsonObject::TryParse(text,json);
}

bool pipe(HANDLE handle) noexcept {
    return handle && handle != INVALID_HANDLE_VALUE && GetFileType(handle) == FILE_TYPE_PIPE &&
        SetHandleInformation(handle,HANDLE_FLAG_INHERIT,0);
}
} // namespace

bool Remote::prepare() noexcept {
    input = GetStdHandle(STD_INPUT_HANDLE);
    output = GetStdHandle(STD_OUTPUT_HANDLE);
    // Clear inheritance before WebView2 creates any child processes.
    return input != output && pipe(input) && pipe(output);
}

bool Remote::start(HWND target) noexcept {
    owner = target;
    stopped = false;
    try {
        reader = std::thread(&Remote::work,this,true);
        writer = std::thread(&Remote::work,this,false);
        return true;
    } catch (...) {
        close();
        return false;
    }
}

void Remote::work(bool reading) noexcept {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        if (reading) readPipe();
        else writePipe();
    } catch (...) {}
    disconnect();
}

void Remote::readPipe() {
    char buffer[4096];
    std::string line;
    for (;;) {
        DWORD size = 0;
        if (!ReadFile(input,buffer,sizeof(buffer),&size,nullptr) || !size) return;
        for (DWORD i = 0; i < size; ++i) {
            if (buffer[i] != '\n') {
                if (line.size() >= maxBytes && !(line.size() == maxBytes && buffer[i] == '\r')) return;
                line += buffer[i];
                continue;
            }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) return;
            const int bytes = static_cast<int>(line.size());
            std::wstring text(line.size(),L'\0');
            const int count = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,line.data(),bytes,text.data(),bytes);
            if (!count) return;
            text.resize(count);
            if (!object(text)) return;
            line.clear();
            std::lock_guard lock(mutex);
            if (stopped || incoming.size() >= maxMessages) return;
            incoming.push_back(L"remote:" + text);
            if (incoming.size() == 1 && !PostMessageW(owner,wake,0,0)) return;
        }
    }
}

void Remote::writePipe() {
    std::string bytes(maxBytes + 1,'\0');
    for (;;) {
        std::wstring text;
        {
            std::unique_lock lock(mutex);
            ready.wait(lock,[this] { return stopped || !outgoing.empty(); });
            if (stopped) return;
            text = std::move(outgoing.front());
            outgoing.pop_front();
        }
        if (!object(text)) return;
        const auto size = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),
            bytes.data(),static_cast<int>(maxBytes),nullptr,nullptr);
        if (!size) return;
        bytes[size] = '\n';
        const DWORD length = static_cast<DWORD>(size + 1);
        for (DWORD offset = 0; offset < length;) {
            DWORD count = 0;
            if (!WriteFile(output,bytes.data()+offset,length-offset,&count,nullptr) || !count) return;
            offset += count;
        }
    }
}

void Remote::send(std::wstring_view json) noexcept {
    try {
        std::lock_guard lock(mutex);
        if (stopped) return;
        if (json.size() <= maxBytes && outgoing.size() < maxMessages) {
            outgoing.emplace_back(json);
            ready.notify_one();
            return;
        }
    } catch (...) {}
    disconnect();
}

bool Remote::take(Messages& batch) noexcept {
    std::lock_guard lock(mutex);
    if (stopped) return false;
    batch.swap(incoming);
    return true;
}

void Remote::disconnect() noexcept {
    std::lock_guard lock(mutex);
    if (stopped) return;
    stopped = true;
    incoming.clear();
    outgoing.clear();
    ready.notify_one();
    PostMessageW(owner,wake,0,0);
}

void Remote::close() noexcept {
    disconnect();
    if (reader.joinable()) CancelSynchronousIo(reader.native_handle());
    if (writer.joinable()) CancelSynchronousIo(writer.native_handle());
}

Remote::~Remote() {
    close();
    // Join only after the message loop exits. Repeat cancellation to cover
    // a worker entering blocking I/O just after the first cancel.
    for (auto* worker : {&reader,&writer}) {
        if (!worker->joinable()) continue;
        while (WaitForSingleObject(worker->native_handle(),10) == WAIT_TIMEOUT)
            CancelSynchronousIo(worker->native_handle());
        worker->join();
    }
}
} // namespace fw::desktop
