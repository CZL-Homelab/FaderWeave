// SPDX-License-Identifier: AGPL-3.0-only
#include "pipewire.hpp"
#include "audio/fingerprint.hpp"
#include <pipewire/pipewire.h>
#include <spa/param/audio/raw-utils.h>
#include <spa/param/buffers.h>
#include <spa/utils/result.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace fw {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr unsigned maxBlock = 2048;
constexpr auto patience = 4500ms;

// Names come from other programs. Replace malformed UTF-8 instead of failing.
std::wstring wide(std::string_view text) {
    static_assert(sizeof(wchar_t) == 4);
    std::wstring out;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i++]);
        const unsigned extra = lead < 0x80 ? 0 : lead >= 0xc2 && lead < 0xe0 ? 1 : lead >= 0xe0 && lead < 0xf0 ? 2 :
            lead >= 0xf0 && lead < 0xf5 ? 3 : 4;
        std::uint32_t code = extra == 0 ? lead : extra < 4 ? lead & (0x3fu >> extra) : 0xfffd;
        for (unsigned k = 0; extra < 4 && k < extra; ++k) {
            if (i >= text.size() || (static_cast<unsigned char>(text[i]) & 0xc0) != 0x80) { code = 0xfffd; break; }
            code = (code << 6) | (static_cast<unsigned char>(text[i++]) & 0x3f);
        }
        if (code > 0x10ffff || (code >= 0xd800 && code < 0xe000)) code = 0xfffd;
        out += static_cast<wchar_t>(code);
    }
    return out;
}
std::string narrow(std::wstring_view text) {
    std::string out;
    for (const auto wide : text) {
        const auto c = static_cast<std::uint32_t>(wide);
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) { out += static_cast<char>(0xc0 | c >> 6); out += static_cast<char>(0x80 | (c & 63)); }
        else if (c < 0x10000) {
            out += static_cast<char>(0xe0 | c >> 12);
            out += static_cast<char>(0x80 | (c >> 6 & 63));
            out += static_cast<char>(0x80 | (c & 63));
        } else {
            out += static_cast<char>(0xf0 | c >> 18);
            out += static_cast<char>(0x80 | (c >> 12 & 63));
            out += static_cast<char>(0x80 | (c >> 6 & 63));
            out += static_cast<char>(0x80 | (c & 63));
        }
    }
    return out;
}

std::string field(const spa_dict* props, const char* key) {
    const auto* value = props ? spa_dict_lookup(props, key) : nullptr;
    return value ? value : "";
}
template<class T = std::uint64_t>
T number(const spa_dict* props, const char* key) {
    const auto text = field(props, key);
    T result = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    return error == std::errc{} && end == text.data() + text.size() ? result : 0;
}

struct Node {
    std::uint64_t serial = 0;
    std::uint32_t client = 0;
    std::string name, title, app;
    bool source = false, sink = false, playback = false;
};
struct Client {
    std::uint32_t pid = 0;
    std::string app;
};
struct Link { std::uint32_t from = 0, to = 0; };

// One connection and a live view of its registry. Everything except wake()
// runs on the thread that called enter().
class Graph {
    pw_loop* loop = nullptr;
    spa_source* signal = nullptr;
    pw_context* context = nullptr;
    pw_core* core = nullptr;
    pw_registry* registry = nullptr;
    spa_hook coreHook{}, registryHook{};
    int pending = 0, reached = -1;
    bool entered = false;

    static Graph& self(void* data) { return *static_cast<Graph*>(data); }
    static void done(void* data, std::uint32_t id, int seq) {
        if (id == PW_ID_CORE) self(data).reached = seq;
    }
    static void error(void* data, std::uint32_t id, int, int, const char*) {
        // Errors on one stream reach that stream. Losing the core ends the run.
        if (id == PW_ID_CORE) self(data).lost = true;
    }
    static void added(void* data, std::uint32_t id, std::uint32_t, const char* type, std::uint32_t, const spa_dict* props) {
        auto& graph = self(data);
        if (!props) return;
        if (!std::strcmp(type, PW_TYPE_INTERFACE_Client)) {
            graph.clients[id] = {number<std::uint32_t>(props, PW_KEY_SEC_PID), field(props, PW_KEY_APP_NAME)};
        } else if (!std::strcmp(type, PW_TYPE_INTERFACE_Link)) {
            graph.links[id] = {number<std::uint32_t>(props, PW_KEY_LINK_OUTPUT_NODE),
                               number<std::uint32_t>(props, PW_KEY_LINK_INPUT_NODE)};
        } else if (!std::strcmp(type, PW_TYPE_INTERFACE_Node)) {
            const auto media = field(props, PW_KEY_MEDIA_CLASS);
            Node node{number(props, PW_KEY_OBJECT_SERIAL), number<std::uint32_t>(props, PW_KEY_CLIENT_ID),
                      field(props, PW_KEY_NODE_NAME), field(props, PW_KEY_NODE_DESCRIPTION), field(props, PW_KEY_APP_NAME)};
            const bool duplex = media == "Audio/Duplex";
            node.source = duplex || media == "Audio/Source" || media == "Audio/Source/Virtual";
            node.sink = duplex || media == "Audio/Sink" || media == "Audio/Sink/Virtual";
            node.playback = media == "Stream/Output/Audio";
            if (node.serial && (node.source || node.sink || node.playback)) graph.nodes[id] = std::move(node);
        }
    }
    static void removed(void* data, std::uint32_t id) {
        auto& graph = self(data);
        graph.clients.erase(id);
        graph.links.erase(id);
        graph.nodes.erase(id);
    }
    static constexpr pw_core_events coreEvents = [] {
        pw_core_events events{};
        events.version = PW_VERSION_CORE_EVENTS;
        events.done = done;
        events.error = error;
        return events;
    }();
    static constexpr pw_registry_events registryEvents = [] {
        pw_registry_events events{};
        events.version = PW_VERSION_REGISTRY_EVENTS;
        events.global = added;
        events.global_remove = removed;
        return events;
    }();
public:
    std::map<std::uint32_t, Client> clients;
    std::map<std::uint32_t, Node> nodes;
    std::map<std::uint32_t, Link> links;
    bool lost = false;

    Graph() {
        static std::once_flag once;
        std::call_once(once, [] { pw_init(nullptr, nullptr); });
        loop = pw_loop_new(nullptr);
        if (loop) signal = pw_loop_add_event(loop, [](void*, std::uint64_t) {}, nullptr);
        if (!signal) {
            if (loop) pw_loop_destroy(loop);
            throw std::runtime_error("PipeWire loop");
        }
    }
    ~Graph() {
        leave();
        pw_loop_destroy_source(loop, signal);
        pw_loop_destroy(loop);
    }
    Graph(const Graph&) = delete;
    Graph& operator=(const Graph&) = delete;

    pw_core* connection() const { return core; }
    void wake() noexcept { pw_loop_signal_event(loop, signal); } // Any thread.
    void iterate(unsigned milliseconds) {
        const auto result = pw_loop_iterate(loop, static_cast<int>(milliseconds));
        if (result < 0 && result != -EINTR) throw Failure{Fault::stream, static_cast<std::uint32_t>(-result)};
    }
    void enter() {
        pw_loop_enter(loop);
        entered = true;
        context = pw_context_new(loop, pw_properties_new(PW_KEY_APP_NAME, "FaderWeave", nullptr), 0);
        if (context) core = pw_context_connect(context, nullptr, 0);
        if (!core) throw Failure{Fault::none, static_cast<std::uint32_t>(errno)};
        pw_core_add_listener(core, &coreHook, &coreEvents, this);
        registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        if (!registry) throw Failure{Fault::none, static_cast<std::uint32_t>(errno)};
        pw_registry_add_listener(registry, &registryHook, &registryEvents, this);
    }
    // Wait until every existing object has been announced.
    template<class Stop> void settle(Stop stop) {
        pending = pw_core_sync(core, PW_ID_CORE, pending);
        const auto deadline = Clock::now() + patience;
        while (reached != pending) {
            if (lost || Clock::now() >= deadline) throw Failure{Fault::none, ETIMEDOUT};
            if (stop()) return;
            iterate(50);
        }
    }
    void leave() noexcept {
        if (registry) { spa_hook_remove(&registryHook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry)); }
        if (core) { spa_hook_remove(&coreHook); pw_core_disconnect(core); }
        if (context) pw_context_destroy(context);
        registry = nullptr;
        core = nullptr;
        context = nullptr;
        if (entered) pw_loop_leave(loop);
        entered = false;
    }
};

struct Stream {
    pw_stream* handle = nullptr;
    spa_hook hook{};
    Kind kind = Kind::empty;
    const spa_io_position* position = nullptr;
    std::uint32_t target = 0;
    std::uint64_t serial = 0;
    bool formatted = false, failed = false, received = false;
    bool due = false; // The server announced a cycle since the last visit.
    Clock::time_point lastRead{}, lastWrite{};

    static Stream& self(void* data) { return *static_cast<Stream*>(data); }
    static void state(void* data, pw_stream_state, pw_stream_state next, const char*) {
        auto& stream = self(data);
        if (next == PW_STREAM_STATE_ERROR || (next == PW_STREAM_STATE_UNCONNECTED && stream.handle)) stream.failed = true;
    }
    // One buffer in use and two waiting. More would render ahead of the captured sound.
    void limit() {
        std::array<std::uint8_t, 256> memory{};
        spa_pod_builder builder{};
        spa_pod_builder_init(&builder, memory.data(), static_cast<std::uint32_t>(memory.size()));
        const spa_pod* params[]{static_cast<const spa_pod*>(spa_pod_builder_add_object(&builder,
            SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers, SPA_PARAM_BUFFERS_buffers, SPA_POD_Int(3)))};
        if (pw_stream_update_params(handle, params, 1) < 0) failed = true;
    }
    static void param(void* data, std::uint32_t id, const spa_pod* value) {
        if (id != SPA_PARAM_Format || !value) return;
        spa_audio_info_raw info{};
        auto& stream = self(data);
        if (spa_format_audio_raw_parse(value, &info) < 0 || info.format != SPA_AUDIO_FORMAT_F32 ||
            info.rate != rate || info.channels != 2) stream.failed = true;
        else {
            stream.formatted = true;
            if (stream.kind == Kind::output) stream.limit();
        }
    }
    static void io(void* data, std::uint32_t id, void* area, std::uint32_t size) {
        if (id == SPA_IO_Position)
            self(data).position = size >= sizeof(spa_io_position) ? static_cast<const spa_io_position*>(area) : nullptr;
    }
    // Length of one server cycle at our rate. Another program can change it at any time.
    unsigned cycle() const noexcept {
        if (!position || !position->clock.rate.denom) return period;
        const auto frames = std::uint64_t{position->clock.duration} * position->clock.rate.num * rate;
        const auto length = (frames + position->clock.rate.denom - 1) / position->clock.rate.denom;
        return length ? static_cast<unsigned>(std::min<std::uint64_t>(length, Timeline::capacity / 2)) : period;
    }
    static void process(void* data) { self(data).due = true; }
    static constexpr pw_stream_events events = [] {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.state_changed = state;
        e.param_changed = param;
        e.io_changed = io;
        e.process = process;
        return e;
    }();

    void close() noexcept {
        if (!handle) return;
        spa_hook_remove(&hook);
        position = nullptr;
        pw_stream_destroy(std::exchange(handle, nullptr));
    }
    ~Stream() { close(); }

    Fault gone() const noexcept { return kind == Kind::app ? Fault::process : Fault::device; }
    bool present(const Graph& graph) const {
        const auto node = graph.nodes.find(target);
        return node != graph.nodes.end() && node->second.serial == serial;
    }
    // A session manager creates the links. Accept only the reviewed device.
    bool linked(const Graph& graph) const {
        const auto id = pw_stream_get_node_id(handle);
        return std::any_of(graph.links.begin(), graph.links.end(), [&](const auto& entry) {
            const auto& link = entry.second;
            return kind == Kind::output ? link.from == id && link.to == target : link.from == target && link.to == id;
        });
    }
    void verify(const Graph& graph) const {
        if (failed || !present(graph) || !linked(graph)) throw gone();
    }

    void connect(Graph& graph, const Device& device, const char* role) {
        kind = device.kind;
        const auto name = narrow(device.endpoint);
        unsigned matches = 0;
        for (const auto& [id, node] : graph.nodes) {
            const bool fits = kind == Kind::app ? node.playback && node.serial == device.birth :
                node.name == name && (kind == Kind::input ? node.source : node.sink);
            if (!fits) continue;
            ++matches;
            target = id;
            serial = node.serial;
        }
        // Never guess between two devices with the same name.
        if (matches != 1) throw gone();

        auto* props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio",
            PW_KEY_MEDIA_CATEGORY, kind == Kind::output ? "Playback" : "Capture",
            PW_KEY_NODE_NAME, role, PW_KEY_NODE_LATENCY, "512/48000",
            // Exactly the reviewed device. No default fallback, no later moves
            // and no remembered volume or target from an earlier run.
            PW_KEY_NODE_DONT_RECONNECT, "true", "node.dont-fallback", "true", "node.dont-move", "true",
            "state.restore-props", "false", "state.restore-target", "false", nullptr);
        if (!props) throw std::bad_alloc();
        pw_properties_setf(props, PW_KEY_TARGET_OBJECT, "%llu", static_cast<unsigned long long>(serial));
        if (kind == Kind::loopback) pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");
        handle = pw_stream_new(graph.connection(), role, props); // Takes ownership of the properties.
        if (!handle) throw Failure{Fault::none, static_cast<std::uint32_t>(errno)};
        pw_stream_add_listener(handle, &hook, &events, this);

        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = rate;
        info.channels = 2;
        info.position[0] = SPA_AUDIO_CHANNEL_FL;
        info.position[1] = SPA_AUDIO_CHANNEL_FR;
        std::array<std::uint8_t, 1024> memory{};
        spa_pod_builder builder{};
        spa_pod_builder_init(&builder, memory.data(), static_cast<std::uint32_t>(memory.size()));
        const spa_pod* params[]{spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info)};
        const auto result = pw_stream_connect(handle, kind == Kind::output ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT,
            // Early calls refill before the queue runs dry, which this worker needs.
            PW_ID_ANY, static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                PW_STREAM_FLAG_DONT_RECONNECT | PW_STREAM_FLAG_EARLY_PROCESS), params, 1);
        if (result < 0) throw Failure{Fault::none, static_cast<std::uint32_t>(-result)};
    }

    // Until every stream has started, discard input and play silence.
    template<class Fill> unsigned play(Fill fill) {
        unsigned total = 0;
        due = false;
        // The request hint shrinks once something is queued. Always supply a full cycle.
        const auto length = cycle();
        while (auto* buffer = pw_stream_dequeue_buffer(handle)) {
            auto& data = buffer->buffer->datas[0];
            const auto room = static_cast<unsigned>(data.maxsize / sizeof(Frame));
            const auto wanted = std::max(length, static_cast<unsigned>(std::min<std::uint64_t>(buffer->requested, room)));
            const auto size = data.data ? std::min(room, wanted) : 0;
            auto* frames = static_cast<Frame*>(data.data);
            for (unsigned first = 0; first < size; first += maxBlock)
                fill(std::span(frames + first, std::min(maxBlock, size - first)));
            data.chunk->offset = 0;
            data.chunk->stride = sizeof(Frame);
            data.chunk->size = size * sizeof(Frame);
            pw_stream_queue_buffer(handle, buffer);
            total = std::max(total, size);
        }
        return total;
    }
    template<class Take> void record(Take take) {
        due = false;
        for (int packet = 0; packet < 12; ++packet) {
            auto* buffer = pw_stream_dequeue_buffer(handle);
            if (!buffer) break;
            const auto& data = buffer->buffer->datas[0];
            const auto offset = std::min(data.chunk->offset, data.maxsize);
            const auto size = static_cast<unsigned>(std::min(data.chunk->size, data.maxsize - offset) / sizeof(Frame));
            if (data.data && size)
                take(std::span(reinterpret_cast<const Frame*>(static_cast<const std::uint8_t*>(data.data) + offset), size));
            pw_stream_queue_buffer(handle, buffer);
        }
    }
};

class PipeWire final : public Backend {
    Graph graph;
    std::atomic<bool> cancelled{false};
    std::array<Stream, maxInputs> ins;
    std::array<Stream, maxOutputs> outs;
    Stream& stream(Side side, unsigned slot) { return side == Side::output ? outs[slot] : ins[slot]; }

    // Keep already opened streams alive while a later one connects.
    void idle() {
        for (auto& input : ins) if (input.handle && input.due) input.record([](auto) {});
        for (auto& output : outs) if (output.handle && output.due)
            output.play([](auto frames) { std::fill(frames.begin(), frames.end(), Frame{}); });
    }
public:
    void enter() override {
        graph.enter();
        graph.settle([&] { return cancelled.load(); });
    }
    unsigned open(Side side, unsigned slot, const Device& device) override {
        auto& target = stream(side, slot);
        const auto role = (side == Side::output ? "FaderWeave.out" : "FaderWeave.in") + std::to_string(slot + 1);
        target.connect(graph, device, role.c_str());
        const auto deadline = Clock::now() + patience;
        unsigned buffer = 0;
        while (!target.formatted || !target.linked(graph) || (side == Side::output && !buffer)) {
            if (cancelled) throw Fault::none;
            if (graph.lost || target.failed || !target.present(graph)) throw target.gone();
            if (Clock::now() >= deadline) throw Failure{Fault::none, ETIMEDOUT};
            graph.iterate(50);
            if (side == Side::output && target.due)
                buffer = target.play([](auto frames) { std::fill(frames.begin(), frames.end(), Frame{}); });
            idle();
        }
        return buffer;
    }
    void start(Side side, unsigned slot) override {
        auto& target = stream(side, slot);
        target.verify(graph);
        target.lastWrite = Clock::now();
    }
    void ready() override {
        // Best effort. Many distributions grant this to desktop users. A child
        // process must not inherit it.
        sched_param priority{};
        priority.sched_priority = 20;
        pthread_setschedparam(pthread_self(), SCHED_FIFO | SCHED_RESET_ON_FORK, &priority);
    }
    void wait(unsigned milliseconds) override {
        graph.iterate(milliseconds);
        if (graph.lost) throw Fault::device;
    }
    void read(unsigned slot, Feed& feed) override {
        auto& input = ins[slot];
        input.verify(graph);
        if (!input.due) return;
        input.record([&](std::span<const Frame> frames) {
            // A paused program sends nothing. Do not join its next sound to the
            // tail of the previous one.
            const auto now = Clock::now();
            if (input.received && now - input.lastRead > 120ms) feed.discontinuity(slot);
            input.lastRead = now;
            input.received = true;
            if (frames.size() > Timeline::capacity) throw Fault::format;
            for (std::size_t first = 0; first < frames.size(); first += maxBlock)
                feed.capture(slot, frames.subspan(first, std::min<std::size_t>(maxBlock, frames.size() - first)));
        });
    }
    void write(unsigned slot, Feed& feed) override {
        auto& output = outs[slot];
        output.verify(graph);
        const auto now = Clock::now();
        if (output.due && output.play([&](auto frames) { feed.render(slot, frames); }))
            output.lastWrite = now;
        else if (now - output.lastWrite > 2s) throw Fault::stalled;
    }
    void close() noexcept override {
        for (auto& output : outs) output.close();
        for (auto& input : ins) input.close();
        graph.leave();
    }
    void cancel() noexcept override {
        cancelled = true;
        graph.wake();
    }
};
} // namespace

Catalog scanPipeWire() {
    Graph graph;
    graph.enter();
    graph.settle([] { return false; });
    Catalog list;
    std::set<std::wstring> seen;
    const auto add = [&](Kind kind, const wchar_t* prefix, const Node& node) {
        auto key = prefix + fingerprint(node.name);
        if (node.name.empty() || !seen.insert(key).second) return;
        list.push_back({kind, std::move(key), wide(node.title.empty() ? node.name : node.title), wide(node.name)});
    };
    for (const auto& [id, node] : graph.nodes) if (node.source) add(Kind::input, L"i:", node);
    for (const auto& [id, node] : graph.nodes) if (node.sink) {
        add(Kind::output, L"o:", node);
        add(Kind::loopback, L"l:", node);
    }
    for (const auto& [id, node] : graph.nodes) {
        if (!node.playback) continue;
        const auto client = graph.clients[node.client];
        if (client.pid == static_cast<std::uint32_t>(getpid())) continue;
        const auto& app = node.app.empty() ? client.app.empty() ? node.name : client.app : node.app;
        // Leave out the media name, which can reveal what is playing.
        auto title = wide(app) + L"  ·  PID " + std::to_wstring(client.pid);
        list.push_back({Kind::app, L"a:" + std::to_wstring(client.pid) + L":" + std::to_wstring(node.serial),
            std::move(title), {}, client.pid, node.serial});
    }
    std::map<std::pair<Kind, std::wstring>, unsigned> duplicates;
    for (const auto& item : list) ++duplicates[{item.kind, item.title}];
    for (auto& item : list) {
        if (duplicates[{item.kind, item.title}] < 2) continue;
        // One program can play several streams. Each is captured separately.
        item.title += L"  ·  " + (item.kind == Kind::app ? L"#" + std::to_wstring(item.birth) : item.key.substr(2, 6));
    }
    return list;
}
std::unique_ptr<Backend> createPipeWire() { return std::make_unique<PipeWire>(); }
} // namespace fw
