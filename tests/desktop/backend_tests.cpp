// SPDX-License-Identifier: AGPL-3.0-only
// Drive the live session path through a scripted backend. No devices.
#include "studio_bridge.hpp"
#include <chrono>
#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
using namespace fw;
using namespace std::chrono_literals;
using Side = Backend::Side;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

struct Script {
    std::mutex mutex;
    std::vector<std::string> calls;
    std::function<void(const std::string&)> on;
    std::atomic<bool> blocked{false};
    std::atomic<float> level{0}, peak{0};
    std::atomic<unsigned> made{0}, closed{0}, destroyed{0};
    std::thread::id worker;

    void call(const std::string& name) {
        {
            std::lock_guard lock(mutex);
            calls.push_back(name);
        }
        if (on) on(name);
    }
    std::string setup() {
        std::lock_guard lock(mutex);
        std::string text;
        for (const auto& name : calls) text += name + ' ';
        return text;
    }
} script;

class Fake final : public Backend {
    std::mutex mutex;
    std::condition_variable wake;
    bool cancelled = false;
    static std::string name(const char* verb, Side side, unsigned slot) {
        return std::string(verb) + (side == Side::output ? ":out" : ":in") + std::to_string(slot);
    }
public:
    Fake() { ++script.made; }
    ~Fake() override { ++script.destroyed; }
    void enter() override {
        script.worker = std::this_thread::get_id();
        script.call("enter");
    }
    unsigned open(Side side, unsigned slot, const Device& device) override {
        script.call(name("open", side, slot));
        if (device.endpoint == L"blocks") {
            script.blocked = true;
            std::unique_lock lock(mutex);
            wake.wait_for(lock, 3s, [&] { return cancelled; });
            throw Fault::process; // As when a pending activation is abandoned.
        }
        return side == Side::output ? 480 + slot : 0;
    }
    void start(Side side, unsigned slot) override { script.call(name("start", side, slot)); }
    void ready() override { script.call("ready"); }
    void wait(unsigned) override {
        if (script.on) script.on("wait");
        std::unique_lock lock(mutex);
        wake.wait_for(lock, 2ms, [&] { return cancelled; });
    }
    void read(unsigned slot, Feed& feed) override {
        if (script.on) script.on("read:in" + std::to_string(slot));
        std::array<Frame, period> block;
        block.fill({script.level, script.level});
        feed.capture(slot, block);
    }
    void write(unsigned slot, Feed& feed) override {
        std::array<Frame, period> block{};
        feed.render(slot, block);
        if (slot == 1) script.peak = block.back().l;
    }
    void close() noexcept override {
        if (script.worker == std::this_thread::get_id()) ++script.closed;
    }
    void cancel() noexcept override {
        {
            std::lock_guard lock(mutex);
            cancelled = true;
        }
        wake.notify_all();
    }
};
std::unique_ptr<Backend> create() { return std::make_unique<Fake>(); }

void reset() {
    script.calls.clear();
    script.on = nullptr;
    script.blocked = false;
    script.level = script.peak = 0;
    script.made = script.closed = script.destroyed = 0;
}

template<class Condition>
Status until(Session& session, Condition done) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    do {
        const auto status = session.poll();
        if (done(status)) return status;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Session timeout");
}
bool ended(const Status& s) { return s.phase == Phase::stopped || s.phase == Phase::failed; }
bool running(const Status& s) { return s.phase == Phase::running; }

Matrix matrix() {
    Matrix mix{};
    mix.inputs = 3;
    mix.outputs = 3;
    mix.sends[1][1] = {1, 1};
    return mix;
}
// Slot 0 stays unassigned on both sides so indices cannot be confused with counts.
Patch patch() {
    Patch p;
    p.inputs[1] = {Kind::input, L"i", L"", L"i"};
    p.inputs[2] = {Kind::app, L"a", L"", {}, 1, 1};
    p.outputs[1] = {Kind::output, L"o", L"", L"o"};
    p.outputs[2] = {Kind::output, L"p", L"", L"p"};
    return p;
}

struct MemorySink final : RecordSink {
    std::vector<std::uint8_t>& bytes;
    explicit MemorySink(std::vector<std::uint8_t>& b) : bytes(b) {}
    RecordError open() noexcept override { return RecordError::none; }
    bool append(std::span<const std::uint8_t> block) noexcept override {
        bytes.insert(bytes.end(), block.begin(), block.end());
        return true;
    }
    bool seal(std::span<const std::uint8_t> header, unsigned length) noexcept override {
        bytes.resize(length);
        std::memcpy(bytes.data(), header.data(), header.size());
        return true;
    }
};

void lifecycle() {
    Session session(create);
    for (unsigned run = 1; run <= 2; ++run) {
        script.calls.clear();
        session.start(patch(), matrix(), false);
        const auto status = until(session, [](auto s) { return running(s) && s.captured && s.rendered; });
        check(status.buffer == 482, "Largest output buffer not reported");
        check(script.setup() == "enter open:out1 open:out2 open:in1 open:in2 "
            "start:in1 start:in2 start:out1 start:out2 ready ", "Unexpected device order or unassigned slot opened");
        session.stop();
        check(until(session, ended).phase == Phase::stopped, "Stop reported a failure");
        check(script.made == run && script.closed == run, "Backend reused or not closed on its worker");
        check(script.destroyed == run, "Stopped backend retained until next start");
    }
}

void samples() {
    Session session(create);
    std::vector<std::uint8_t> file, rejected;
    script.level = 0.25f;
    session.start(patch(), matrix(), false);
    until(session, [](auto s) { return running(s) && std::abs(script.peak - 0.25f) < 1e-4f; });
    check(!session.startRecording(0, std::make_unique<MemorySink>(rejected)), "Recorded an unassigned output");
    check(session.startRecording(1, std::make_unique<MemorySink>(file)), "Recording refused");
    until(session, [&](auto) { return session.recordingStatus().frames >= 4 * period; });
    session.stopRecording();
    until(session, [&](auto) { return session.recordingStatus().phase == RecordPhase::saved; });
    check(file.size() > 44 && file[44 + 2] == 0x20 && file[file.size() - 1] == 0x20, "Take differs from the output");
    auto muted = matrix();
    muted.sends[1][1] = {};
    session.apply(muted);
    until(session, [](auto) { return script.peak == 0; });
    session.stop();
    until(session, ended);
}

void failure(const char* at, std::function<void()> raise, Fault fault, unsigned slot, bool output, unsigned detail) {
    reset();
    Session session(create);
    script.on = [&](const std::string& name) { if (name == at) raise(); };
    session.start(patch(), matrix(), false);
    const auto status = until(session, ended);
    check(status.phase == Phase::failed && status.fault == fault, "Wrong fault");
    check(status.slot == slot && status.output == output && status.detail == detail, "Wrong fault location");
    check(script.closed == 1, "Failed backend not closed");
    check(script.destroyed == 1, "Failed backend retained until next start");
}

void failures() {
    const auto code = [] { throw Failure{Fault::none, 0x80004005u}; };
    failure("enter", code, Fault::init, 0, false, 0x80004005u);
    failure("open:out2", code, Fault::render, 2, true, 0x80004005u);
    failure("open:in1", code, Fault::capture, 1, false, 0x80004005u);
    failure("open:in2", code, Fault::process, 2, false, 0x80004005u);
    failure("start:out1", code, Fault::stream, 1, true, 0x80004005u);
    failure("open:out1", [] { throw Failure{Fault::busy, 7}; }, Fault::busy, 1, true, 7);
    failure("read:in1", [] { throw Fault::device; }, Fault::device, 1, false, 0);
    failure("ready", [] { throw std::runtime_error("other"); }, Fault::init, 3, true, 0);
    failure("wait", [pass=0]() mutable { if (++pass==2) throw Fault::stream; }, Fault::stream, 3, true, 0);
}

void cancellation() {
    Session session(create);
    auto p = patch();
    p.inputs[2].endpoint = L"blocks";
    session.start(p, matrix(), false);
    until(session, [](auto) { return script.blocked.load(); });
    const auto begun = std::chrono::steady_clock::now();
    session.stop();
    check(until(session, ended).phase == Phase::stopped, "A cancelled open became a failure");
    check(script.destroyed == 1, "Cancelled backend retained until next start");
    check(std::chrono::steady_clock::now() - begun < 2s, "Stop did not interrupt a pending open");
    check(script.setup().find("start:") == std::string::npos && script.closed == 1, "Streams started after cancel");
    {
        // Destroying a running session must stop and release its devices.
        Session abandoned(create);
        abandoned.start(patch(), matrix(), false);
        until(abandoned, running);
    }
    check(script.closed == 2, "Destruction left a backend open");
}

void diagnostics() {
    std::wstring result;
    bool catalog = false;
    StudioBridge bridge([&](std::wstring_view text) {
        if (text.find(L"catalog") != text.npos) catalog = true;
        if (text.find(L"playback") != text.npos || text.find(L"captureMute") != text.npos) result = text;
    }, {create, [] {
        return Catalog{{Kind::input,L"i",L"in",L"left"}, {Kind::output,L"a",L"bus",L"right"},
                       {Kind::output,L"b",L"other",L"refuse"}};
    }, [](const std::wstring& id) { return id == L"right" ? Playback::muted : Playback::denied; }});
    const auto wait = [&](auto ready) {
        for (int i = 0; i < 500 && !ready(); ++i) { std::this_thread::sleep_for(2ms); bridge.poll(); }
        check(ready(), "Missing diagnostic event");
    };
    bridge.request(LR"({"action":"devices"})");
    wait([&] { return catalog; });
    bridge.request(LR"({"action":"start","run":1,"probe":false,"inputs":["i"],"outputs":["a","b"],
        "plan":{"processing":[[false,false,false]],"sends":[[1,1],[1,1]]}})");
    wait([&] { return bridge.running(); });
    bridge.request(LR"({"action":"playback","run":2,"slot":1,"ticket":1})");
    bridge.request(LR"({"action":"playback","run":1,"slot":1,"ticket":2})");
    wait([&] { return !result.empty(); });
    check(result.find(L"muted") != result.npos && result.find(L"right") == result.npos &&
          json::Value::parse(result)[L"ticket"].number() == 2, "Wrong playback identity");
    result.clear();
    bridge.request(LR"({"action":"playback","run":1,"slot":2,"ticket":3})");
    wait([&] { return !result.empty(); });
    check(result.find(L"denied") != result.npos && bridge.running(), "Read error stopped audio");
    result.clear();
    bridge.request(LR"({"action":"captureMute","run":1,"slot":1,"ticket":4})");
    wait([&] { return !result.empty(); });
    check(result.find(L"denied")!=result.npos && result.find(L"left")==result.npos,"capture identity");
    catalog=false;
    bridge.request(LR"({"action":"devices","run":1})");
    wait([&] { return catalog; });
    check(bridge.running() && script.made==1,"browsing interrupted audio");
    bridge.stop();
    wait([&] { return !bridge.active(); });
    check(!bridge.timer(false) && script.made == 1, "Diagnostic worker or stream leaked");
}

void withoutBackend() {
    Session session;
    bool refused = false;
    try { session.start(patch(), matrix(), false); } catch (const std::logic_error&) { refused = true; }
    check(refused, "Live mix started without a backend");
    session.start({}, matrix(), true);
    until(session, running);
    session.stop();
    check(until(session, ended).phase == Phase::stopped && !script.made, "Silent test touched a backend");
}
} // namespace

int main() try {
    for (const auto test : {lifecycle, samples, failures, cancellation, diagnostics, withoutBackend}) {
        reset();
        test();
    }
    std::cout << "Backend order, samples, recording tap, fault location, cancel and silent test passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
