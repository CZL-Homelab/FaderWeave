// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/recorder.hpp"
#include "audio/session.hpp"
#include "bridge.hpp"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <chrono>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace fw;
using namespace std::chrono_literals;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

// A disposable in-memory file. Simulate an arbitrarily slow append, a short
// write or a failed flush without opening a dialog, device or filesystem path.
struct File {
    std::vector<std::uint8_t> bytes;
    std::atomic<bool> blocked{false}, release{true};
    RecordError opening = RecordError::none;
    unsigned failAfter = UINT32_MAX;
    bool flush = true, sealed = false, closed = false;
    unsigned number(unsigned offset, unsigned length = 4) const {
        unsigned value = 0;
        while (length) value = (value << 8) | bytes.at(offset + --length);
        return value;
    }
    void verify(unsigned frames) const {
        check(sealed && closed && bytes.size() == 44 + frames * 6, "Incomplete WAV");
        check(!std::memcmp(bytes.data(), "RIFF", 4) && !std::memcmp(bytes.data()+8,"WAVEfmt ",8) &&
            !std::memcmp(bytes.data()+36, "data", 4), "Unexpected file signature");
        check(number(4) + 8 == bytes.size() && number(16) == 16 && number(20,2) == 1 &&
            number(22,2) == 2 && number(24) == 48000 && number(28) == 288000 &&
            number(32,2) == 6 && number(34,2) == 24 && number(40) == frames * 6, "Incorrect WAV header");
    }
};

struct MemorySink final : RecordSink {
    File& file;
    explicit MemorySink(File& f) : file(f) {}
    ~MemorySink() override { file.closed = true; }
    RecordError open() noexcept override { return file.opening; }
    bool append(std::span<const std::uint8_t> bytes) noexcept override {
        if (!file.bytes.empty() && !file.release) {
            file.blocked = true;
            auto deadline = std::chrono::steady_clock::now() + 3s;
            while (!file.release && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
        }
        const auto available = file.failAfter - file.bytes.size();
        for (auto value : bytes.first(std::min(bytes.size(), available))) file.bytes.push_back(value);
        return bytes.size() <= available;
    }
    bool seal(std::span<const std::uint8_t> header, unsigned length) noexcept override {
        file.sealed = true;
        file.bytes.resize(length);
        std::memcpy(file.bytes.data(), header.data(), header.size());
        return file.flush;
    }
};

template<class Condition>
RecordStatus wait(Recorder& recorder, Condition ready) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    do {
        const auto result = recorder.poll();
        if (ready(result)) return result;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Recorder timeout");
}

void begin(Recorder& recorder, File& file, unsigned slot = 0) {
    check(recorder.start(slot, std::make_unique<MemorySink>(file)), "Start failed");
    wait(recorder, [](auto s) { return s.phase == RecordPhase::recording; });
}
void finish(Recorder& recorder, RecordError error, unsigned frames) {
    const auto state = wait(recorder, [](auto s) {
        return s.phase == RecordPhase::failed || s.phase == RecordPhase::saved;
    });
    check(state.reason == error && state.frames == frames, "Wrong outcome or frame count");
    check((state.phase == RecordPhase::saved) == (error == RecordError::none), "False success");
}

void stereo() {
    File file, unused, next;
    Recorder recorder;
    const Frame block[]{{0.5f,-0.5f},{-1,1},{0,std::numeric_limits<float>::quiet_NaN()}};
    recorder.push(recorder.ticket(), 1, block);
    check(!recorder.start(0, {}) && !recorder.start(maxOutputs, std::make_unique<MemorySink>(unused)),
        "Invalid request accepted");
    begin(recorder, file, 1);
    const auto previous = recorder.ticket();
    check(!recorder.start(0, std::make_unique<MemorySink>(unused)), "Nested take");
    recorder.push(recorder.ticket(), 0, block);
    recorder.push(recorder.ticket(), 1, block);
    recorder.stop();
    recorder.push(recorder.ticket(), 1, block);
    finish(recorder, RecordError::none, 3);
    file.verify(3);
    check(file.number(44,3) == 0x400000 && file.number(47,3) == 0xc00000 &&
        file.number(50,3) == 0x800000 && file.number(53,3) == 0x7fffff &&
        !file.number(56,3) && !file.number(59,3), "PCM24 packing");
    // Reproduce a render thread descheduled across a stop and a new take.
    begin(recorder, next, 1);
    recorder.push(previous, 1, block);
    const Frame silence[]{{0,0}};
    recorder.push(recorder.ticket(), 1, silence);
    recorder.stop();
    finish(recorder, RecordError::none, 1);
    next.verify(1);
    check(!next.number(44,3) && !next.number(47,3), "Old output crossed takes");
}

void continuity() {
    File file;
    Recorder recorder;
    begin(recorder, file);
    std::array<Frame, 479> block{};
    unsigned position = 0;
    for (unsigned i = 0; i < 300; ++i) {
        for (auto& f : block) f = {static_cast<float>(++position) / 8388608.f, 0};
        recorder.push(recorder.ticket(), 0, block);
        if (i % 60 == 59) wait(recorder, [&](auto s) { return s.frames == position; });
    }
    recorder.stop();
    finish(recorder, RecordError::none, position);
    file.verify(position);
    for (unsigned i = 0; i < position; ++i)
        check(file.number(44 + i * 6,3) == i + 1 && !file.number(47 + i * 6,3), "Queue discontinuity");
}

void storage() {
    File slow, full, failed, existing, lost, empty, header;
    Recorder recorder;
    std::array<Frame, 1024> block{};
    slow.release = false;
    begin(recorder, slow);
    recorder.push(recorder.ticket(), 0, block);
    wait(recorder, [&](auto) { return slow.blocked.load(); });
    for (unsigned i = 0; i < Recorder::capacity / block.size(); ++i) recorder.push(recorder.ticket(), 0, block);
    check(recorder.poll().reason == RecordError::overflow && !slow.release, "Slow disk blocked producer");
    slow.release = true;
    finish(recorder, RecordError::overflow, Recorder::capacity);
    slow.verify(Recorder::capacity);

    full.failAfter = 44 + 6 * 1024 + 1;
    begin(recorder, full);
    recorder.push(recorder.ticket(), 0, block);
    wait(recorder, [](auto s) { return s.frames == 1024; });
    recorder.push(recorder.ticket(), 0, block);
    finish(recorder, RecordError::write, 1024);
    full.verify(1024);
    failed.flush = false;
    begin(recorder, failed);
    recorder.push(recorder.ticket(), 0, block);
    recorder.stop();
    finish(recorder, RecordError::write, 1024);
    failed.verify(1024);

    existing.opening = RecordError::exists;
    check(recorder.start(0, std::make_unique<MemorySink>(existing)), "Cannot test existing destination");
    finish(recorder, RecordError::exists, 0);
    check(existing.closed && !existing.sealed && existing.bytes.empty(), "Existing file modified");
    header.failAfter = 0;
    check(recorder.start(0, std::make_unique<MemorySink>(header)), "Cannot test header failure");
    finish(recorder, RecordError::write, 0);
    begin(recorder, lost);
    recorder.push(recorder.ticket(), 0, block);
    recorder.stop(RecordError::interrupted);
    finish(recorder, RecordError::interrupted, 1024);
    lost.verify(1024);
    begin(recorder, empty);
    recorder.stop();
    finish(recorder, RecordError::empty, 0);
    empty.verify(0);

    File limited;
    Recorder shortTake(1024);
    begin(shortTake, limited);
    shortTake.push(shortTake.ticket(), 0, block);
    shortTake.push(shortTake.ticket(), 0, block);
    finish(shortTake, RecordError::limit, 1024);
    limited.verify(1024);
}

void simultaneousStops() {
    File file;
    Recorder recorder;
    std::jthread producer([&](std::stop_token stop) {
        const Frame a[]{{0.25f, 0}}, b[]{{0, -0.25f}};
        while (!stop.stop_requested()) {
            recorder.push(recorder.ticket(), 0, a);
            recorder.push(recorder.ticket(), 1, b);
            std::this_thread::sleep_for(1ms);
        }
    });
    for (unsigned i = 0; i < 8; ++i) {
        file.bytes.clear();
        file.sealed = file.closed = false;
        const auto slot = i % 2;
        begin(recorder, file, slot);
        wait(recorder, [](auto s) { return s.frames >= 2; });
        recorder.stop();
        auto result = wait(recorder, [](auto s) { return s.phase == RecordPhase::saved; });
        file.verify(result.frames);
        for (unsigned n = 0; n < result.frames; ++n) {
            check(file.number(44 + 6*n,3) == (slot ? 0u : 0x200000u) &&
                file.number(47 + 6*n,3) == (slot ? 0xe00000u : 0u), "Take crossed a stop boundary");
        }
    }
}

void rehearsal() {
    File file;
    {
        auto mixer = std::make_unique<Mixer>();
        Matrix mix{};
        mix.inputs = 1;
        mix.outputs = 2;
        mix.sends[0][0] = {4, 4};
        mix.sends[0][1] = {1, 1};
        mixer->apply(mix);
        std::array<Frame, period> audio{}, rendered{};
        audio.fill({0.5f, -0.5f});
        Recorder recorder;
        begin(recorder, file);
        for (unsigned i = 0; i < 12; ++i) {
            if (i == 8) {
                mix.sends[0][0] = {};
                mixer->apply(mix);
            }
            mixer->capture(0, audio);
            for (unsigned slot = 0; slot < mix.outputs; ++slot) {
                const auto take = recorder.ticket();
                mixer->render(slot, rendered);
                recorder.push(take, slot, rendered);
            }
        }
        // Closing without an explicit stop must drain the writer.
    }
    file.verify(12 * period);
    const auto peak = file.number(44 + 7 * period * 6, 3);
    check(peak > 7400000 && peak < 7500000, "Recording missed final limiter");
    for (unsigned i = 44 + 8 * period * 6; i < file.bytes.size(); ++i)
        check(!file.bytes[i], "Muted bus leaked into recording");
}

void probeSession() {
    File file, rejected;
    Session session;
    check(!session.startRecording(0, std::make_unique<MemorySink>(rejected)), "Recorded while stopped");
    Matrix mix{};
    mix.inputs = 1;
    mix.outputs = 2;
    mix.sends[0][1] = {1, 1};
    session.start({}, mix, true);
    const auto waitFor = [&](auto condition) {
        auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline) {
            const auto status = session.poll();
            check(status.phase != Phase::failed, "Silent probe failed");
            if (condition(status, session.recordingStatus())) return;
            std::this_thread::sleep_for(2ms);
        }
        throw std::runtime_error("Session tap timeout");
    };
    waitFor([](auto status, auto) { return status.phase == Phase::running; });
    check(!session.startRecording(2, std::make_unique<MemorySink>(rejected)), "Recorded absent output");
    check(session.startRecording(1, std::make_unique<MemorySink>(file)), "Could not record probe");
    waitFor([](auto, auto take) { return take.frames >= 8 * period; });
    mix.sends[0][1] = {};
    session.apply(mix);
    waitFor([](auto status, auto) { return status.updated && !status.meters.outputs[1].l; });
    const auto muted = session.recordingStatus().frames;
    waitFor([&](auto, auto take) { return take.frames >= muted + 8 * period; });
    file.release = false;
    waitFor([&](auto, auto) { return file.blocked.load(); });
    session.stop();
    waitFor([](auto status, auto take) {
        return status.phase == Phase::stopped && take.phase == RecordPhase::finishing;
    });
    bool refused = false;
    try { session.start({}, mix, true); } catch (const std::logic_error&) { refused = true; }
    check(refused, "A new run started before the previous WAV was closed");
    file.release = true;
    waitFor([](auto status, auto take) {
        return status.phase == Phase::stopped && take.phase == RecordPhase::saved;
    });
    const auto frames = session.recordingStatus().frames;
    file.verify(frames);
    check(frames % period == 0, "Partial probe frame");
    check(std::any_of(file.bytes.begin() + 44, file.bytes.end(),
        [](auto v) { return v != 0; }), "Probe samples missing");
    for (unsigned i = 0; i < 6 * period; ++i)
        check(!file.bytes[file.bytes.size()-1-i], "Muted probe leaked through recording");
}

void ownerOnly() {
    using winrt::Windows::Data::Json::JsonObject;
    std::vector<std::wstring> reports;
    Bridge bridge([&](std::wstring_view value) {
        if (value.find(L"\"record\"") != value.npos) reports.emplace_back(value);
    }, true);
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],
        "plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})");
    for (unsigned i = 0; i < 500 && !bridge.running(); ++i) {
        std::this_thread::sleep_for(5ms);
        bridge.poll();
    }
    check(bridge.running(), "Isolated bridge did not start");
    for (const auto message : {
        LR"({"action":"record","op":"start","run":2,"slot":0})",
        LR"({"action":"record","op":"start","run":1,"slot":1})",
        LR"({"action":"record","op":"start","run":1,"slot":0,"path":"ignored"})",
        LR"({"action":"record","op":"start","run":1,"slot":0,"confirmed":true})",
        LR"({"action":"record","op":"resume","run":1,"slot":0})"
    }) bridge.request(message);
    check(reports.empty() && !bridge.recording(), "Invalid recording request reached approval");
    bridge.request(LR"({"action":"record","op":"start","run":1,"slot":0})");
    bridge.poll();
    check(reports.size() == 1 && !bridge.recording() && bridge.running(), "Test requested a native dialog");
    const auto result = JsonObject::Parse(reports.front());
    check(result.Size() == 6 && result.GetNamedString(L"type") == L"record" &&
        result.GetNamedNumber(L"run") == 1 && result.GetNamedNumber(L"slot") == 0 &&
        result.GetNamedNumber(L"frames") == 0 && result.GetNamedString(L"phase") == L"failed" &&
        result.GetNamedString(L"reason") == L"unavailable", "Invalid recording status envelope");
    bridge.stop();
}
} // namespace

int main() try {
    stereo();
    continuity();
    storage();
    simultaneousStops();
    rehearsal();
    probeSession();
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    ownerOnly();
    winrt::uninit_apartment();
    std::cout << "Memory WAV, bus isolation, queue wrap, limiter, faults, close and silent Studio passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
