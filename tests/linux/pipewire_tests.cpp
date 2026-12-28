// SPDX-License-Identifier: AGPL-3.0-only
// Runs only against the private server from pipewire.mjs. All sound is synthetic.
#include "audio/fingerprint.hpp"
#include "audio/pipewire.hpp"
#include <pipewire/pipewire.h>
#include <spa/param/audio/raw-utils.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <numbers>

using namespace fw;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
#define check(condition) do { if (!(condition)) { \
    std::cerr << __FILE__ << ':' << __LINE__ << ": " #condition "\n"; std::_Exit(1); } } while (false)

template<class Test> bool eventually(Test test, std::chrono::milliseconds limit = 6s) {
    for (const auto end = Clock::now() + limit; Clock::now() < end; std::this_thread::sleep_for(20ms))
        if (test()) return true;
    return test();
}

// An independent client: a tone generator or a meter, on its own connection.
class Client {
    pw_thread_loop* loop = nullptr;
    pw_context* context = nullptr;
    pw_core* core = nullptr;
    pw_stream* stream = nullptr;
    spa_hook hook{};
    const bool playing;
    const float frequency;
    double angle = 0;
    // One second at most.
    std::mutex mutex;
    std::vector<float> samples;

    static void process(void* data) { static_cast<Client*>(data)->process(); }
    void process() {
        auto* buffer = pw_stream_dequeue_buffer(stream);
        if (!buffer) return;
        auto& block = buffer->buffer->datas[0];
        auto* frames = static_cast<Frame*>(block.data);
        if (playing) {
            const auto size = std::min<unsigned>(block.maxsize / sizeof(Frame), buffer->requested ? buffer->requested : period);
            for (unsigned i = 0; i < size; ++i) {
                const auto value = .25f * static_cast<float>(std::sin(angle));
                frames[i] = {value, value};
                angle = std::fmod(angle + 2 * std::numbers::pi * frequency / rate, 2 * std::numbers::pi);
            }
            block.chunk->offset = 0;
            block.chunk->stride = sizeof(Frame);
            block.chunk->size = size * sizeof(Frame);
        } else {
            std::lock_guard lock(mutex);
            for (unsigned i = 0; i < block.chunk->size / sizeof(Frame); ++i) samples.push_back(frames[i].l);
            if (samples.size() > rate) samples.erase(samples.begin(), samples.end() - rate);
        }
        pw_stream_queue_buffer(stream, buffer);
    }
    static constexpr pw_stream_events events = [] {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.process = process;
        return e;
    }();
public:
    // Tone: an application stream, or a microphone when media is Audio/Source.
    // Meter: the monitor of a sink.
    Client(bool play, const char* name, const char* media, const char* target, float hertz = 0) : playing(play), frequency(hertz) {
        pw_init(nullptr, nullptr);
        loop = pw_thread_loop_new(name, nullptr);
        context = pw_context_new(pw_thread_loop_get_loop(loop), nullptr, 0);
        check(!pw_thread_loop_start(loop));
        pw_thread_loop_lock(loop);
        core = pw_context_connect(context, pw_properties_new(PW_KEY_APP_NAME, name, nullptr), 0);
        check(core);
        auto* props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, play ? "Playback" : "Capture",
            PW_KEY_NODE_NAME, name, PW_KEY_NODE_DESCRIPTION, name, PW_KEY_APP_NAME, name,
            PW_KEY_MEDIA_NAME, "Private title", PW_KEY_NODE_LATENCY, "480/48000", nullptr);
        if (media) pw_properties_set(props, PW_KEY_MEDIA_CLASS, media);
        if (target) pw_properties_set(props, PW_KEY_TARGET_OBJECT, target);
        if (!play) pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");
        stream = pw_stream_new(core, name, props);
        pw_stream_add_listener(stream, &hook, &events, this);
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = rate;
        info.channels = 2;
        info.position[0] = SPA_AUDIO_CHANNEL_FL;
        info.position[1] = SPA_AUDIO_CHANNEL_FR;
        std::array<std::uint8_t, 1024> memory{};
        spa_pod_builder builder{};
        spa_pod_builder_init(&builder, memory.data(), memory.size());
        const spa_pod* params[]{spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info)};
        const int flags = PW_STREAM_FLAG_MAP_BUFFERS | (media ? 0 : PW_STREAM_FLAG_AUTOCONNECT);
        check(pw_stream_connect(stream, play ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT, PW_ID_ANY,
            static_cast<pw_stream_flags>(flags), params, 1) >= 0);
        pw_thread_loop_unlock(loop);
    }
    ~Client() {
        pw_thread_loop_lock(loop);
        pw_stream_destroy(stream);
        pw_core_disconnect(core);
        pw_thread_loop_unlock(loop);
        pw_thread_loop_stop(loop);
        pw_context_destroy(context);
        pw_thread_loop_destroy(loop);
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Amplitude of one frequency over the latest 100 ms.
    float level(float hertz) {
        std::lock_guard lock(mutex);
        constexpr unsigned window = rate / 10;
        if (samples.size() < window) return 0;
        double re = 0, im = 0;
        for (unsigned i = 0; i < window; ++i) {
            const double phase = 2 * std::numbers::pi * hertz * i / rate;
            re += samples[samples.size() - window + i] * std::cos(phase);
            im += samples[samples.size() - window + i] * std::sin(phase);
        }
        return static_cast<float>(2 * std::hypot(re, im) / window);
    }
    // Everything except one tone over half a second. Reveals gaps, repeats and
    // clicks that a level alone hides.
    float residue(float hertz) {
        std::lock_guard lock(mutex);
        constexpr unsigned window = rate / 2;
        if (samples.size() < window) return 1;
        const auto* data = samples.data() + samples.size() - window;
        double re = 0, im = 0, rest = 0;
        for (unsigned i = 0; i < window; ++i) {
            const double phase = 2 * std::numbers::pi * hertz * i / rate;
            re += data[i] * std::cos(phase) * 2 / window;
            im += data[i] * std::sin(phase) * 2 / window;
        }
        for (unsigned i = 0; i < window; ++i) {
            const double phase = 2 * std::numbers::pi * hertz * i / rate;
            rest = std::max(rest, std::abs(data[i] - re * std::cos(phase) - im * std::sin(phase)));
        }
        return static_cast<float>(rest);
    }
};

// A separate program that plays a tone until it is stopped.
struct Program {
    pid_t pid;
    explicit Program(const char* self, const char* hertz) : pid(fork()) {
        if (!pid) {
            execl(self, self, "tone", hertz, nullptr);
            _exit(127);
        }
        check(pid > 0);
    }
    void stop() {
        if (pid <= 0) return;
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        pid = 0;
    }
    ~Program() { stop(); }
};

const Device* find(const Catalog& list, Kind kind, std::wstring_view title) {
    for (const auto& item : list) if (item.kind == kind && item.title.starts_with(title)) return &item;
    return nullptr;
}
Device need(Kind kind, std::wstring_view title) {
    Device result;
    check(eventually([&] {
        const auto list = scanPipeWire();
        const auto* item = find(list, kind, title);
        if (item) result = *item;
        return item != nullptr;
    }));
    return result;
}
bool runs(Session& session) {
    Status last;
    const bool ok = eventually([&] { last = session.poll(); return last.phase == Phase::running || last.phase == Phase::failed; });
    if (last.phase != Phase::running) std::cerr << "fault " << int(last.fault) << " detail " << last.detail << " slot " << last.slot << '\n';
    return ok && last.phase == Phase::running;
}
Status ended(Session& session, std::chrono::milliseconds limit = 6s) {
    Status last;
    check(eventually([&] { last = session.poll(); return last.phase == Phase::stopped || last.phase == Phase::failed; }, limit));
    return last;
}
Matrix route(unsigned inputs, unsigned outputs) {
    Matrix mix{};
    mix.inputs = inputs;
    mix.outputs = outputs;
    return mix;
}

constexpr float micTone = 440, appTone = 1000;

void vectors() {
    check(fingerprint("") == L"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    check(fingerprint("abc") == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    check(fingerprint("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        L"248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

void catalog(const Program& program) {
    need(Kind::app, L"fw-test-app");
    const auto list = scanPipeWire();
    for (const auto* title : {L"Test headphones", L"Test cable"}) {
        const auto* output = find(list, Kind::output, title);
        const auto* loopback = find(list, Kind::loopback, title);
        check(output && loopback && output->key.starts_with(L"o:") && loopback->key.starts_with(L"l:"));
        check(output->key.size() == 66 && output->key.substr(2) == loopback->key.substr(2));
        check(!find(list, Kind::input, title));
    }
    const auto* mic = find(list, Kind::input, L"fw-test-mic");
    check(mic && mic->key.starts_with(L"i:") && mic->key.size() == 66);
    const auto* app = find(list, Kind::app, L"fw-test-app");
    check(app && app->pid == static_cast<std::uint32_t>(program.pid) && app->birth);
    check(app->key == L"a:" + std::to_wstring(app->pid) + L":" + std::to_wstring(app->birth));
    unsigned apps = 0;
    for (const auto& item : list) {
        check(item.title.find(L"Private title") == std::wstring::npos);
        apps += item.kind == Kind::app;
    }
    check(apps == 1);
    // Keys must survive a second scan.
    const auto again = scanPipeWire();
    check(find(again, Kind::output, L"Test cable")->key == find(list, Kind::output, L"Test cable")->key);
}

void mixing() {
    Client headphones(false, "fw-meter-a", nullptr, "fw-test-a");
    Client cable(false, "fw-meter-b", nullptr, "fw-test-b");
    Session session(createPipeWire);
    Patch patch;
    patch.inputs[0] = need(Kind::input, L"fw-test-mic");
    patch.inputs[2] = need(Kind::app, L"fw-test-app");
    patch.outputs[0] = need(Kind::output, L"Test headphones");
    patch.outputs[1] = need(Kind::output, L"Test cable");
    // The program plays into the default sink on its own. Measure the difference.
    auto mix = route(3, 2);
    mix.sends[0][0] = {1, 1};
    mix.sends[0][1] = {1, 1};
    session.start(patch, mix, false);
    check(runs(session));
    check(eventually([&] { return headphones.level(micTone) > .2f && cable.level(micTone) > .2f; }));

    // The other destination carries only the microphone. It must be continuous.
    const bool defaultIsCable = cable.level(appTone) > .1f;
    auto& other = defaultIsCable ? headphones : cable;
    session.poll();
    // After a pause of the whole machine, the mixer works off the backlog with a
    // tiny speed change instead of a jump. That takes about twelve seconds.
    check(eventually([&] { return other.residue(micTone) < .002f; }, 20s));
    unsigned resyncs = 0;
    float worst = 0;
    for (unsigned i = 0; i < 6; ++i) {
        std::this_thread::sleep_for(250ms);
        resyncs += session.poll().meters.resyncs;
        worst = std::max(worst, other.residue(micTone));
    }
    std::cout << "Residue " << worst << ", resyncs " << resyncs << '\n';

    // Closing one send leaves the other destination untouched.
    mix.sends[0][1] = {};
    session.apply(mix);
    check(eventually([&] { return cable.level(micTone) < .001f; }));
    check(headphones.level(micTone) > .2f);

    const auto quiet = [&](Client& meter) { return meter.level(appTone); };
    check(quiet(other) < .001f);
    mix.sends[2][defaultIsCable ? 0 : 1] = {1, 1};
    session.apply(mix);
    check(eventually([&] { return quiet(other) > .2f; }));

    const auto status = session.poll();
    check(status.phase == Phase::running && status.buffer > 0 && status.captured > 0 && status.rendered > 0);
    session.stop();
    check(ended(session).phase == Phase::stopped);
    check(eventually([&] { return headphones.level(micTone) < .001f && quiet(other) < .001f; }));
}

void loopback() {
    // The program plays into the default sink. Send that sink's monitor to the other one.
    Client headphones(false, "fw-meter-a", nullptr, "fw-test-a");
    Client cable(false, "fw-meter-b", nullptr, "fw-test-b");
    check(eventually([&] { return std::max(headphones.level(appTone), cable.level(appTone)) > .1f; }));
    const bool fromCable = cable.level(appTone) > .1f;
    Session session(createPipeWire);
    Patch patch;
    patch.inputs[0] = need(Kind::loopback, fromCable ? L"Test cable" : L"Test headphones");
    patch.outputs[0] = need(Kind::output, fromCable ? L"Test headphones" : L"Test cable");
    auto mix = route(1, 1);
    mix.sends[0][0] = {1, 1};
    session.start(patch, mix, false);
    check(runs(session));
    check(eventually([&] { return (fromCable ? headphones : cable).level(appTone) > .1f; }));
    session.stop();
    check(ended(session).phase == Phase::stopped);
}

void missing(const char* self) {
    Session session(createPipeWire);
    auto mix = route(1, 1);
    mix.sends[0][0] = {1, 1};
    Patch patch;
    patch.outputs[0] = need(Kind::output, L"Test cable");
    // An absent device must fail. It must never open the default device instead.
    patch.inputs[0] = {Kind::input, L"i:absent", L"Absent", L"fw-test-absent"};
    session.start(patch, mix, false);
    auto status = ended(session);
    check(status.phase == Phase::failed && status.fault == Fault::device && status.slot == 0 && !status.output);

    // Losing a microphone during a run ends it.
    {
        auto extra = std::make_unique<Client>(true, "fw-test-extra", "Audio/Source", nullptr, micTone);
        patch.inputs[0] = need(Kind::input, L"fw-test-extra");
        session.start(patch, mix, false);
        check(runs(session));
        extra.reset();
        status = ended(session);
        check(status.phase == Phase::failed && status.fault == Fault::device);
    }
    // So does a program that exits. Its serial is never reused.
    Program program(self, "700");
    Device device;
    check(eventually([&] {
        for (const auto& item : scanPipeWire())
            if (item.kind == Kind::app && item.pid == static_cast<std::uint32_t>(program.pid)) device = item;
        return device.kind == Kind::app;
    }));
    patch.inputs[0] = device;
    session.start(patch, mix, false);
    check(runs(session));
    program.stop();
    status = ended(session);
    check(status.phase == Phase::failed && status.fault == Fault::process);
    session.start(patch, mix, false);
    status = ended(session);
    check(status.phase == Phase::failed && status.fault == Fault::process);
}

void restarts() {
    Session session(createPipeWire);
    Patch patch;
    patch.inputs[0] = need(Kind::input, L"fw-test-mic");
    patch.outputs[0] = need(Kind::output, L"Test cable");
    auto mix = route(1, 1);
    mix.sends[0][0] = {1, 1};
    for (unsigned run = 0; run < 5; ++run) {
        session.start(patch, mix, false);
        check(runs(session));
        session.stop();
        check(ended(session).phase == Phase::stopped);
    }
    // Stop at different points while devices are still opening.
    for (unsigned run = 0; run < 12; ++run) {
        session.start(patch, mix, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(run * 3));
        const auto before = Clock::now();
        session.stop();
        check(ended(session).phase == Phase::stopped);
        check(Clock::now() - before < 1s);
    }
    // Nothing of the run may remain on the server.
    check(eventually([] {
        for (const auto& item : scanPipeWire()) if (item.title.starts_with(L"FaderWeave")) return false;
        return true;
    }));
}
} // namespace

int main(int argc, char** argv) {
    const auto* expected = std::getenv("FW_SYNTHETIC_PIPEWIRE");
    const auto* runtime = std::getenv("PIPEWIRE_RUNTIME_DIR");
    if (!expected || !runtime || std::strcmp(expected, runtime) || std::getenv("PIPEWIRE_REMOTE") ||
        !std::filesystem::exists(std::filesystem::path(runtime) / "pipewire-0")) {
        std::cerr << "Run this test through tests/linux/pipewire.mjs. It must not reach a real audio session.\n";
        return 2;
    }
    if (argc == 3 && !std::strcmp(argv[1], "tone")) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        Client tone(true, "fw-test-app", nullptr, nullptr, std::strtof(argv[2], nullptr));
        for (;;) pause();
    }
    const auto step = [](const char* name, const auto& test) { test(); std::cout << name << " passed\n" << std::flush; };
    step("Fingerprint", vectors);
    Client mic(true, "fw-test-mic", "Audio/Source", nullptr, micTone);
    Program program(argv[0], "1000");
    step("Catalog", [&] { need(Kind::input, L"fw-test-mic"); catalog(program); });
    step("Mixing", mixing);
    if (argc == 2 && !std::strcmp(argv[1], "mixing")) return 0;
    step("Loopback", loopback);
    step("Missing devices", [&] { missing(argv[0]); });
    step("Restarts", restarts);
}
