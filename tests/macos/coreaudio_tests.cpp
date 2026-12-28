// SPDX-License-Identifier: AGPL-3.0-only
// Simulated devices only. This executable does not link the code that reaches
// Core Audio devices, so it cannot open, list or change a real one.
#include "audio/coreaudio.hpp"
#include "audio/fingerprint.hpp"
#include <unistd.h>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <numbers>
#include <optional>

using namespace fw;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
#define check(condition) do { if (!(condition)) { \
    std::cerr << __FILE__ << ':' << __LINE__ << ": " #condition "\n"; std::_Exit(1); } } while (false)

constexpr double tone = 440;

// A device with its own clock. Channels are interleaved or in separate buffers.
struct Simulated {
    Layout layout{48000, 512, 2, 0, 1};
    double drift = 1; // Actual rate over nominal rate.
    bool interleaved = true, missing = false, denied = false;
    std::shared_ptr<Line> line; // Present while the device runs.
    unsigned opened = 0, open = 0;
    double next = 0, frequency = tone;
    std::uint64_t clock = 0;
    float level = .25f;
    std::vector<std::vector<float>> heard;
    std::mutex mutex;

    void tick(bool output) {
        const auto width = layout.channels, frames = layout.cycle;
        std::vector<float> samples(std::size_t{width} * frames, output ? 9.f : 0.f);
        const auto at = [&](unsigned channel, unsigned frame) -> float& {
            return samples[interleaved ? frame * width + channel : channel * frames + frame];
        };
        std::vector<std::byte> memory(offsetof(AudioBufferList, mBuffers) + width * sizeof(AudioBuffer));
        auto& list = *reinterpret_cast<AudioBufferList*>(memory.data());
        list.mNumberBuffers = interleaved ? 1 : width;
        for (unsigned i = 0; i < list.mNumberBuffers; ++i) {
            const auto count = interleaved ? width : 1;
            list.mBuffers[i] = {count, static_cast<UInt32>(count * frames * sizeof(float)), samples.data() + i * frames};
        }
        if (!output) {
            for (unsigned k = 0; k < frames; ++k) {
                const auto value = level * static_cast<float>(std::sin(2 * std::numbers::pi * frequency * static_cast<double>(clock + k) / layout.rate));
                at(layout.left, k) = at(layout.right, k) = value;
            }
            line->capture(list);
        } else {
            line->play(list);
            heard.resize(width);
            for (unsigned c = 0; c < width; ++c) {
                for (unsigned k = 0; k < frames; ++k) heard[c].push_back(at(c, k));
                const auto keep = static_cast<std::size_t>(layout.rate);
                if (heard[c].size() > keep) heard[c].erase(heard[c].begin(), heard[c].end() - static_cast<std::ptrdiff_t>(keep));
            }
        }
        clock += frames;
        next += frames / (layout.rate * drift);
    }
    // Amplitude of the tone over the last half second, and everything besides it.
    std::pair<double, double> measure(unsigned channel = 0) const {
        const auto& data = heard.at(channel);
        const auto window = static_cast<unsigned>(layout.rate / 2);
        check(data.size() >= window);
        const auto* first = data.data() + data.size() - window;
        const double step = 2 * std::numbers::pi * frequency / layout.rate;
        double re = 0, im = 0, rest = 0;
        for (unsigned i = 0; i < window; ++i) {
            re += first[i] * std::cos(step * i) * 2 / window;
            im += first[i] * std::sin(step * i) * 2 / window;
        }
        for (unsigned i = 0; i < window; ++i)
            rest = std::max(rest, std::abs(first[i] - re * std::cos(step * i) - im * std::sin(step * i)));
        return {std::hypot(re, im), rest};
    }
    // Sharpest bend relative to a clean tone, which gives 1. A skipped or repeated
    // sample stands out even while drift correction varies the pitch slightly.
    double bend() const {
        const auto& data = heard.at(0);
        double worst = 0;
        for (std::size_t i = data.size() / 2; i + 2 < data.size(); ++i)
            worst = std::max(worst, std::abs(double{data[i]} - 2.0 * data[i + 1] + data[i + 2]));
        const double step = 2 * std::numbers::pi * frequency / layout.rate;
        return worst / (.25 * step * step);
    }
};

struct SimulatedPort final : Port {
    Simulated& device;
    std::shared_ptr<Line> line;
    SimulatedPort(Simulated& d, std::shared_ptr<Line> l) : device(d), line(std::move(l)) { ++device.open; ++device.opened; }
    ~SimulatedPort() override {
        std::lock_guard lock(device.mutex);
        device.line.reset();
        --device.open;
    }
    Layout layout() const override { return device.layout; }
    void start() override {
        std::lock_guard lock(device.mutex);
        device.line = line;
    }
};

struct SimulatedHal final : Hal {
    std::map<std::wstring, Simulated> devices;
    std::vector<Endpoint> listed;
    std::vector<fw::Program> playing;
    std::chrono::milliseconds delay{0};
    std::optional<Moment> moment; // Simulated time, unless devices run on threads.
    Moment now() const noexcept override { return moment ? *moment : Hal::now(); }
    std::vector<Endpoint> endpoints() override { return listed; }
    std::vector<fw::Program> programs() override { return playing; }
    std::unique_ptr<Port> open(const Device& device, std::shared_ptr<Line> line) override {
        std::this_thread::sleep_for(delay);
        const auto found = devices.find(device.endpoint);
        if (found == devices.end() || found->second.missing) throw device.kind == Kind::app ? Fault::process : Fault::device;
        if (found->second.denied) throw Fault::permission;
        return std::make_unique<SimulatedPort>(found->second, std::move(line));
    }
    unsigned open() const {
        unsigned total = 0;
        for (const auto& [uid, device] : devices) total += device.open;
        return total;
    }
};

Device use(Kind kind, const wchar_t* uid) { return {kind, uid, uid, uid}; }

// Runs the backend on simulated time, so results do not depend on this computer's load.
struct Bench {
    SimulatedHal& hal;
    std::unique_ptr<Backend> backend = createCoreAudio(hal);
    std::unique_ptr<Mixer> mixer = std::make_unique<Mixer>();
    Recorder recorder;
    Feed feed{*mixer, recorder};
    std::vector<Device> inputs, outputs;
    Matrix mix{};
    unsigned buffer = 0;
    double now = 0, asleep = 0;

    void advance(double to) {
        const auto ms = [](double seconds) { return std::chrono::milliseconds(std::llround(seconds * 1000)); };
        now = to;
        hal.moment = {ms(now), ms(now - asleep)};
    }
    Bench(SimulatedHal& h, std::vector<Device> ins, std::vector<Device> outs) : hal(h), inputs(std::move(ins)), outputs(std::move(outs)) {
        advance(0);
        mix.inputs = static_cast<unsigned>(inputs.size());
        mix.outputs = static_cast<unsigned>(outputs.size());
        mix.sends[0][0] = {1, 1};
        mixer->apply(mix);
        backend->enter();
        for (unsigned j = 0; j < mix.outputs; ++j) buffer = std::max(buffer, backend->open(Backend::Side::output, j, outputs[j]));
        for (unsigned i = 0; i < mix.inputs; ++i) check(backend->open(Backend::Side::input, i, inputs[i]) == 0);
        for (unsigned i = 0; i < mix.inputs; ++i) backend->start(Backend::Side::input, i);
        for (unsigned j = 0; j < mix.outputs; ++j) backend->start(Backend::Side::output, j);
        backend->ready();
    }
    ~Bench() { backend->close(); }
    void visit() {
        backend->wait(0);
        for (unsigned i = 0; i < mix.inputs; ++i) backend->read(i, feed);
        for (unsigned j = 0; j < mix.outputs; ++j) backend->write(j, feed);
    }
    bool isOutput(const std::wstring& uid) const {
        return std::any_of(outputs.begin(), outputs.end(), [&](const auto& d) { return d.endpoint == uid; });
    }
    void run(double seconds, bool working = true) {
        for (const auto end = now + seconds;;) {
            std::pair<const std::wstring, Simulated>* first = nullptr;
            for (auto& item : hal.devices) if (item.second.line && (!first || item.second.next < first->second.next)) first = &item;
            if (!first || first->second.next >= end) { advance(end); return; }
            advance(first->second.next);
            first->second.tick(isOutput(first->first));
            if (working) visit();
        }
    }
    unsigned resyncs() { return mixer->readMeters().resyncs; }
};

template<class Action> Fault fault(Action action) {
    try { action(); }
    catch (Fault f) { return f; }
    catch (const Failure& f) { return f.fault; }
    return Fault::none;
}

void catalog() {
    SimulatedHal hal;
    hal.listed = {{L"mic", L"Test mic", true, false}, {L"headset", L"Test headset", true, true},
                  {L"twin-a", L"Twin", false, true}, {L"twin-b", L"Twin", false, true}};
    hal.playing = {{1234, 99, L"Player"}, {static_cast<std::uint32_t>(getpid()), 5, L"Self"}, {77, 0, L"Gone"}};
    const auto list = scanCoreAudio(hal);
    const auto count = [&](Kind kind) { return std::count_if(list.begin(), list.end(), [&](const auto& d) { return d.kind == kind; }); };
    check(count(Kind::input) == 2 && count(Kind::output) == 3 && count(Kind::loopback) == 3 && count(Kind::app) == 1);
    for (const auto& item : list) {
        if (item.kind == Kind::app) {
            check(item.key == L"a:1234:99" && item.title == L"Player  ·  PID 1234" && item.pid == 1234 && item.birth == 99);
            continue;
        }
        // Device identifiers can contain serial numbers. Only their hash leaves the backend.
        check(item.key.size() == 66 && item.key.find(item.endpoint) == std::wstring::npos);
        check(item.endpoint.starts_with(L"twin") == (item.title.find(L"  ·  ") != std::wstring::npos));
    }
    check(list[3].title != list[5].title);
    check(scanCoreAudio(hal)[0].key == list[0].key);
    check(fingerprint("abc") == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

void cycles() {
    check(preferredCycle(48000, 512, 15, 4096) == 512);
    check(preferredCycle(44100, 512, 14, 4096) == 512);
    check(preferredCycle(24000, 512, 64, 4096) == 240);
    check(preferredCycle(16000, 512, 256, 4096) == 256);
    check(preferredCycle(48000, 4096, 4096, 4096) == 4096);
}

void mixing() {
    struct Case { Layout in, out; double drift; };
    for (const auto& c : {Case{{48000, 512, 2, 0, 1}, {48000, 512, 2, 0, 1}, 1},
                          Case{{48000, 480, 2, 0, 1}, {48000, 512, 2, 0, 1}, 1.0002},
                          Case{{44100, 512, 2, 0, 1}, {48000, 512, 2, 0, 1}, 1},
                          Case{{48000, 512, 2, 0, 1}, {44100, 512, 2, 0, 1}, .9998},
                          Case{{24000, 240, 1, 0, 0}, {48000, 512, 2, 0, 1}, 1},
                          Case{{16000, 160, 1, 0, 0}, {24000, 240, 2, 0, 1}, 1},
                          Case{{96000, 512, 2, 0, 1}, {192000, 512, 2, 0, 1}, 1},
                          Case{{48000, 128, 2, 0, 1}, {48000, 2048, 2, 0, 1}, 1}}) {
        SimulatedHal hal;
        hal.devices[L"mic"].layout = c.in;
        hal.devices[L"mic"].drift = c.drift;
        hal.devices[L"speaker"].layout = c.out;
        Bench bench(hal, {use(Kind::input, L"mic")}, {use(Kind::output, L"speaker")});
        check(bench.buffer == std::lround(2 * c.out.cycle * rate / c.out.rate));
        bench.run(20);
        bench.resyncs();
        bench.run(5);
        hal.devices[L"speaker"].frequency *= c.drift; // As the other clock hears it.
        const auto resyncs = bench.resyncs();
        const auto bend = hal.devices[L"speaker"].bend();
        const auto [level, rest] = hal.devices[L"speaker"].measure();
        std::cout << c.in.rate << " -> " << c.out.rate << ": level " << level << ", residue " << rest << ", bend " << bend << ", resyncs " << resyncs << '\n';
        check(!resyncs && std::abs(level - .25) < .003 && rest < .03 && bend < 1.5);
    }
}

void channels() {
    for (const bool interleaved : {true, false}) {
        SimulatedHal hal;
        auto& mic = hal.devices[L"mic"];
        auto& speaker = hal.devices[L"speaker"];
        auto& mono = hal.devices[L"mono"];
        mic.layout = {48000, 512, 8, 4, 5};
        speaker.layout = {48000, 512, 6, 2, 3};
        mono.layout = {48000, 512, 1, 0, 0};
        mic.interleaved = speaker.interleaved = interleaved;
        Bench bench(hal, {use(Kind::input, L"mic")}, {use(Kind::output, L"speaker"), use(Kind::output, L"mono")});
        bench.mix.sends[0][0] = {1, .5f};
        bench.mix.sends[0][1] = {1, 0};
        bench.mixer->apply(bench.mix);
        bench.run(3);
        check(std::abs(speaker.measure(2).first - .25) < .002 && std::abs(speaker.measure(3).first - .125) < .002);
        // Other channels must be silent, not left as they were.
        for (const auto quiet : {0u, 1u, 4u, 5u}) for (const auto v : speaker.heard[quiet]) check(v == 0);
        check(std::abs(mono.measure().first - .125) < .002);
    }
}

void muting() {
    SimulatedHal hal;
    auto& a = hal.devices[L"a"];
    auto& b = hal.devices[L"b"];
    hal.devices[L"mic"];
    b.layout.rate = 44100;
    Bench bench(hal, {use(Kind::input, L"mic")}, {use(Kind::output, L"a"), use(Kind::output, L"b")});
    bench.mix.sends[0][1] = {1, 1};
    bench.mixer->apply(bench.mix);
    bench.run(3);
    check(a.measure().first > .24 && b.measure().first > .24);
    bench.mix.sends[0][1] = {};
    bench.mixer->apply(bench.mix);
    // Only what the device already holds may still play.
    bench.run(.05);
    b.heard.clear();
    bench.run(1);
    for (const auto v : b.heard[0]) check(std::abs(v) < 1e-6f);
    check(a.measure().first > .24 && a.measure().second < .002);
}

void backlog() {
    SimulatedHal hal;
    auto& mic = hal.devices[L"mic"];
    auto& speaker = hal.devices[L"speaker"];
    Bench bench(hal, {use(Kind::input, L"mic")}, {use(Kind::output, L"speaker")});
    bench.run(2);
    // The worker misses a second. The microphone is quiet by the time it returns.
    bench.run(.6, false);
    mic.level = 0;
    bench.run(.4, false);
    bench.resyncs();
    speaker.heard.clear();
    bench.run(1);
    check(bench.resyncs() > 0);
    for (const auto v : speaker.heard[0]) check(v == 0);
    mic.level = .25f;
    bench.run(3);
    check(speaker.measure().first > .24 && speaker.measure().second < .002);
}

void pauses() {
    SimulatedHal hal;
    auto& mic = hal.devices[L"mic"];
    auto& speaker = hal.devices[L"speaker"];
    Bench bench(hal, {use(Kind::input, L"mic")}, {use(Kind::output, L"speaker")});
    bench.run(2);
    // The computer sleeps for an hour. The run continues without the old sound.
    bench.resyncs();
    bench.asleep = 3600;
    for (auto* device : {&mic, &speaker}) device->next += 3600;
    bench.advance(bench.now + 3600);
    bench.visit();
    check(!bench.resyncs());
    bench.run(3);
    check(bench.resyncs() == 1 && speaker.measure().first > .24 && speaker.bend() < 1.5);
    // Awake, a device that stops asking for sound ends the run after two seconds.
    speaker.next += 100;
    bench.run(1.9);
    check(fault([&] { bench.run(.3); }) == Fault::stalled);
}

void switching() {
    // Opening the headset's microphone lowers the rate of its speaker.
    SimulatedHal hal;
    auto& speaker = hal.devices[L"speaker"];
    auto& other = hal.devices[L"other"];
    hal.devices[L"mic"].layout = {24000, 240, 1, 0, 0};
    Bench bench(hal, {use(Kind::input, L"mic")}, {use(Kind::output, L"speaker"), use(Kind::output, L"other")});
    bench.mix.sends[0][1] = {1, 1};
    bench.mixer->apply(bench.mix);
    bench.run(1);
    // A notification without a difference changes nothing.
    speaker.line->notify(Line::Notice::changed);
    bench.run(.1);
    check(speaker.opened == 1);
    speaker.layout = {24000, 240, 2, 0, 1};
    speaker.heard.clear();
    speaker.line->notify(Line::Notice::changed);
    bench.run(20); // The mixer works off the extra reserve with a tiny speed change.
    check(speaker.opened == 2 && speaker.open == 1 && other.opened == 1);
    check(speaker.measure().first > .24 && speaker.bend() < 1.5 && other.measure().first > .24 && other.bend() < 1.5);
    // The microphone can stop and return in the same format.
    hal.devices[L"mic"].line->notify(Line::Notice::stopped);
    bench.run(3);
    check(hal.devices[L"mic"].opened == 2 && speaker.measure().first > .24);
    // A device that never settles ends the run.
    check(fault([&] {
        for (int i = 0; i < 10; ++i) {
            speaker.line->notify(Line::Notice::stopped);
            bench.run(.1);
        }
    }) == Fault::format);
    check(speaker.opened < 10);
}

void refusals() {
    const auto attempt = [](SimulatedHal& hal, Kind kind) {
        return fault([&] { Bench bench(hal, {use(kind, L"mic")}, {use(Kind::output, L"speaker")}); });
    };
    SimulatedHal hal;
    hal.devices[L"speaker"];
    check(attempt(hal, Kind::input) == Fault::device && attempt(hal, Kind::app) == Fault::process);
    auto& mic = hal.devices[L"mic"];
    check(attempt(hal, Kind::input) == Fault::none);
    mic.denied = true;
    check(attempt(hal, Kind::input) == Fault::permission);
    mic.denied = false;
    for (const Layout bad : {Layout{0, 512, 2, 0, 1}, Layout{48000, 0, 2, 0, 1}, Layout{48000, 512, 0, 0, 0},
                             Layout{48000, 512, 2, 0, 2}, Layout{48000, 1024, 2, 0, 1}}) {
        mic.layout = bad;
        check(attempt(hal, Kind::input) == Fault::format);
    }
    check(!hal.open());
}

Status ended(Session& session, std::chrono::milliseconds limit = 5s) {
    for (const auto end = Clock::now() + limit; Clock::now() < end; std::this_thread::sleep_for(5ms)) {
        const auto status = session.poll();
        if (status.phase == Phase::stopped || status.phase == Phase::failed) return status;
    }
    check(!"The session did not end");
    return {};
}

SimulatedHal* live = nullptr;
std::unique_ptr<Backend> simulated() { return createCoreAudio(*live); }

// The complete session with its worker thread and devices on their own threads.
void sessions() {
    SimulatedHal hal;
    live = &hal;
    hal.devices[L"mic"];
    hal.devices[L"speaker"];
    std::atomic<bool> stop{false}, frozen{false};
    std::vector<std::thread> clocks;
    for (auto& [uid, device] : hal.devices) clocks.emplace_back([&, output = uid == L"speaker"] {
        for (auto next = Clock::now(); !stop; std::this_thread::sleep_until(next += 10ms)) {
            std::lock_guard lock(device.mutex);
            if (device.line && !(output && frozen)) device.tick(output);
        }
    });
    Patch patch;
    patch.inputs[0] = use(Kind::input, L"mic");
    patch.outputs[0] = use(Kind::output, L"speaker");
    Matrix mix{};
    mix.inputs = mix.outputs = 1;
    mix.sends[0][0] = {1, 1};
    Session session(simulated);
    const auto begin = [&] {
        session.start(patch, mix, false);
        for (const auto end = Clock::now() + 5s;;) {
            const auto status = session.poll();
            check(status.phase != Phase::failed && Clock::now() < end);
            if (status.phase == Phase::running && status.updated && status.captured && status.rendered) return;
            std::this_thread::sleep_for(5ms);
        }
    };
    for (int run = 0; run < 5; ++run) {
        begin();
        session.stop();
        check(ended(session).phase == Phase::stopped && !hal.open());
    }
    // Stop at different points while devices are still opening.
    hal.delay = 10ms;
    for (int run = 0; run < 10; ++run) {
        session.start(patch, mix, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(run * 3));
        const auto before = Clock::now();
        session.stop();
        check(ended(session).phase == Phase::stopped && Clock::now() - before < 1s && !hal.open());
    }
    hal.delay = 0ms;
    const auto lose = [&](const wchar_t* uid) {
        auto& device = hal.devices[uid];
        std::lock_guard lock(device.mutex);
        device.line->notify(Line::Notice::lost);
    };
    begin();
    lose(L"mic");
    auto status = ended(session);
    check(status.phase == Phase::failed && status.fault == Fault::device && !status.output && !hal.open());
    patch.inputs[0].kind = Kind::app;
    begin();
    lose(L"mic");
    check(ended(session).fault == Fault::process);
    // A device that stops asking for sound must not hang the run.
    begin();
    frozen = true;
    status = ended(session);
    check(status.phase == Phase::failed && status.fault == Fault::stalled && status.output && !hal.open());
    stop = true;
    for (auto& clock : clocks) clock.join();
}
} // namespace

int main() {
    const auto step = [](const char* name, const auto& test) { test(); std::cout << name << " passed\n" << std::flush; };
    step("Catalog", catalog);
    step("Buffer sizes", cycles);
    step("Mixing", mixing);
    step("Channels", channels);
    step("Muting", muting);
    step("Backlog", backlog);
    step("Pauses", pauses);
    step("Format changes", switching);
    step("Refusals", refusals);
    step("Sessions", sessions);
}
