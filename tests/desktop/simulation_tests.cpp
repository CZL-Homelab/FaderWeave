// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <winrt/Windows.Data.Json.h>

using namespace fw;

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int registration = 0;
BOOL WINAPI install(HWND window, int id, UINT mods, UINT key) {
    if (window || registration || mods != (MOD_CONTROL | MOD_NOREPEAT) || key != VK_F7) return FALSE;
    registration = id;
    return TRUE;
}
BOOL WINAPI release(HWND, int id) {
    if (registration != id) return FALSE;
    registration = 0;
    return TRUE;
}
} // namespace

namespace fw {
// Only the test executable has this access. The bridge runs its normal probe
// session. The deterministic renderer uses its pending plan, never a device.
struct Simulation {
    static void bind(Bridge& bridge) {
        check(bridge.test && bridge.probing() && !bridge.registered() && !bridge.window,
              "expected isolated probe");
        bridge.keys.install = install;
        bridge.keys.remove = release;
        bridge.keys.replace(nullptr, {L"Ctrl+F7"});
        check(registration && bridge.registered() == 1 && bridge.conflicts() == 0, "mock registration");
    }
    static Matrix snapshot(Bridge& bridge) {
        check(bridge.test && bridge.probing(), "probe stopped");
        std::lock_guard lock(bridge.audio.mutex);
        return bridge.audio.pending;
    }
};
} // namespace fw

namespace {
constexpr unsigned inputs = 5, mic2 = 1;
struct Scene {
    const char* name;
    unsigned outputs;
    // Bit zero denotes channel 1. Define input sends and expected bus
    // membership independently so transposed, omitted and extra routes fail.
    std::array<unsigned, inputs> sends;
    std::array<unsigned, 4> expected;
};
constexpr Scene scenes[] = {
    // Host, phone, tablet, OBS return, player -> monitor, OBS, phone, tablet.
    {"Interview",4,{0b1111,0b1011,0b0111,0b0001,0b1111},{0b11111,0b10111,0b10101,0b10011}},
    // Two mics, game, party return, player -> headphones, party, broadcast.
    {"Game",3,{0b110,0b110,0b101,0b001,0b101},{0b11100,0b00011,0b10111}},
    // Two mics, presentation, remote participants, player -> headphones, call.
    {"Meeting",2,{0b10,0b10,0b11,0b01,0b01},{0b11100,0b00111}}
};

std::wstring plan(const Scene& scene, bool muted) {
    std::wstring out = LR"({"sends":[)";
    for (unsigned i = 0; i < inputs; ++i) {
        for (unsigned j = 0; j < scene.outputs; ++j) {
            if (i || j) out += L',';
            const bool send = (scene.sends[i] & (1u << j)) && !(muted && i == mic2);
            out += send ? L"[1,1]" : L"[0,0]";
        }
    }
    out += LR"(],"processing":[)";
    for (unsigned i = 0; i < inputs; ++i) {
        if (i) out += L',';
        out += L"[false,false,false]";
    }
    return out + L"]}";
}

// Different stereo sequences on each input. Leave plenty of headroom so
// exact sums can be checked independently of the limiter.
Frame signal(unsigned i, unsigned n) {
    const float left = static_cast<float>((n * (2*i + 3) + 17*i) % 127 + 1);
    const float right = static_cast<float>((n * (3*i + 5) + 7*i) % 113 + 1);
    return {left / 1024, -right / 1024};
}
void compare(Frame value, Frame expected) {
    check(std::abs(value.l - expected.l) < 1e-6f && std::abs(value.r - expected.r) < 1e-6f,
          "unexpected stereo output");
}

struct Render {
    const Scene& scene;
    std::unique_ptr<Mixer> mixer = std::make_unique<Mixer>();
    unsigned clock = 0, resume = 0, checked = 0;
    bool muted = false, missing = false;
    std::array<Frame, 1024> block{};

    void tick(unsigned size) {
        auto samples = std::span(block).first(size);
        for (unsigned i = 0; i < inputs; ++i) {
            if (i == mic2 && missing) continue;
            for (unsigned k = 0; k < size; ++k) {
                // A distinct signal while muted detects stale playback on reopen.
                samples[k] = i == mic2 && muted ? Frame{-0.25f,0.25f} : signal(i,clock+k);
            }
            mixer->capture(i,samples);
        }
        for (unsigned j = 0; j < scene.outputs; ++j) {
            mixer->render(j,samples);
            for (unsigned k = 0; k < size; ++k) {
                Frame expected{};
                for (unsigned i = 0; i < inputs; ++i) {
                    if (!(scene.expected[j] & (1u << i))) continue;
                    if (i == mic2 && (muted || missing)) continue;
                    const auto first = Timeline::target + (i == mic2 ? resume : 0);
                    if (clock < first) continue;
                    const auto ramp = std::min(size,rate / 200);
                    const float gain = clock == first && k < ramp ? float(k + 1) / ramp : 1;
                    const auto s = signal(i,clock + k - Timeline::target);
                    expected.l += s.l * gain;
                    expected.r += s.r * gain;
                }
                compare(samples[k],expected);
            }
            checked += size;
        }
        clock += size;
    }
    void prime() {
        resume = clock;
        tick(period);
        tick(period);
        tick(128);
    }
    void packets() {
        for (unsigned size : {64u, 240u, 480u, 96u, 1024u, 320u}) tick(size);
    }
    void drift() {
        // With constant, binary-weighted identifiers, interpolation at any
        // fractional read position must preserve every input on its own buses.
        check(mixer->readMeters().resyncs == 1, "expected only deliberate dropout");
        for (unsigned n = 0; n < 4000; ++n) {
            for (unsigned i = 0; i < inputs; ++i) {
                const float bit = float(1u << i) / 128;
                std::fill_n(block.begin(),period,Frame{bit, -bit * 0.5f});
                mixer->capture(i,std::span(block).first(period));
            }
            for (unsigned j = 0; j < scene.outputs; ++j) {
                const unsigned adjustment = n % 10 == 0 ? 1 : 0;
                auto out = std::span(block).first(j % 2 ? period + adjustment : period - adjustment);
                mixer->render(j,out);
                if (n < 3) continue;
                const float sum = float(scene.expected[j]) / 128;
                for (auto value : out) compare(value,{sum,-sum * 0.5f});
                checked += static_cast<unsigned>(out.size());
            }
        }
        check(!mixer->readMeters().resyncs, "clock drift resynchronized a route");
    }
};

void run(const Scene& scene) {
    unsigned serial = 0;
    bool failed = false;
    Bridge bridge([&](const wchar_t* data) {
        const auto event = winrt::Windows::Data::Json::JsonObject::Parse(data);
        const auto type = event.GetNamedString(L"type");
        if (type == L"rejected" || type == L"shortcutTimeout") failed = true;
        if (type == L"hotkey") {
            ++serial;
            if (event.GetNamedString(L"key") != L"Ctrl+F7" || event.GetNamedBoolean(L"tray") ||
                event.GetNamedNumber(L"serial") != serial) failed = true;
        }
    }, true);
    std::wstring start = LR"({"action":"start","probe":true,"run":1,"inputs":["a","b","c","d","e"],"outputs":[)";
    for (unsigned j = 0; j < scene.outputs; ++j) start += j ? LR"(,"null")" : LR"("null")";
    bridge.request(start + LR"(],"plan":)" + plan(scene,false) + L"}");
    for (int i = 0; i < 400 && !bridge.running(); ++i) { Sleep(5); bridge.poll(true); }
    check(bridge.probing(), "probe did not start");
    bridge.request(LR"({"action":"hotkeys","run":1,"epoch":1,"keys":["Ctrl+F7"],"toggle":"Ctrl+F7","slot":2,"muted":false})");
    Simulation::bind(bridge);
    Render render{scene};
    auto apply = [&] { render.mixer->apply(Simulation::snapshot(bridge)); };
    apply();
    render.prime();
    render.packets();
    const int id = registration;
    const auto chord = MAKELPARAM(MOD_CONTROL,VK_F7);
    bridge.key(id,MAKELPARAM(0,VK_F7));
    bridge.key(id+1,chord);
    check(!serial && bridge.muted() == 0, "wrong key accepted");
    bridge.key(id,chord);
    check(serial == 1 && bridge.muted() == -1, "missing mute request");
    apply();
    render.muted = true;
    render.packets(); // First block after key, before any renderer reply.
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":)" + plan(scene,true) + L"}");
    bridge.request(LR"({"action":"keyState","run":1,"epoch":1,"serial":1,"muted":true})");
    check(bridge.muted() == 1, "mute not acknowledged");
    apply();
    render.packets();
    bridge.key(id,chord);
    bridge.request(LR"({"action":"mix","run":1,"revision":2,"plan":)" + plan(scene,false) + L"}");
    bridge.request(LR"({"action":"keyState","run":1,"epoch":1,"serial":1,"muted":false})");
    check(serial == 2 && bridge.muted() == -1, "stale reply opened input");
    apply();
    render.packets();
    bridge.request(LR"({"action":"keyState","run":1,"epoch":1,"serial":2,"muted":false})");
    check(bridge.muted() == 0, "unmute not acknowledged");
    apply();
    render.muted = false;
    render.prime();
    render.packets();
    bridge.request(LR"({"action":"hold","op":"arm","run":1,"epoch":1,"slot":2,"talk":"Ctrl+F6","cough":"Ctrl+F9","global":false})");
    const auto gate = [&](bool closed) {
        const auto matrix = Simulation::snapshot(bridge);
        for (unsigned i=0; i<inputs; ++i) for (unsigned j=0; j<scene.outputs; ++j) {
            const bool enabled = (scene.sends[i] & (1u<<j)) && !(i==mic2 && closed);
            check((matrix.sends[i][j].l>0)==enabled,"hold crossed strip boundary");
        }
    };
    gate(true);
    const auto talk = LR"({"action":"hold","op":"key","run":1,"epoch":1,"key":"Ctrl+F6","down":true})";
    const auto cough = LR"({"action":"hold","op":"key","run":1,"epoch":1,"key":"Ctrl+F9","down":true})";
    const auto releaseCough = LR"({"action":"hold","op":"key","run":1,"epoch":1,"key":"Ctrl+F9","down":false})";
    bridge.request(talk);
    bridge.request(talk);
    gate(false);
    bridge.request(cough);
    gate(true);
    bridge.loseHold();
    bridge.request(releaseCough);
    bridge.request(talk);
    gate(true); // Focus loss latched cough. A late up cannot undo it.
    bridge.request(cough);
    bridge.request(releaseCough);
    gate(false);
    bridge.loseHold();
    gate(true);
    bridge.request(talk);
    bridge.request(cough);
    bridge.request(LR"({"action":"mix","run":1,"revision":3,"plan":)" + plan(scene,true) + L"}");
    bridge.request(releaseCough);
    gate(true);
    bridge.request(LR"({"action":"hold","op":"clear","run":1,"epoch":1})");
    bridge.request(LR"({"action":"hold","op":"arm","run":1,"epoch":2,"slot":2,"talk":"","cough":"Ctrl+F9","global":true})");
    bridge.request(LR"({"action":"mix","run":1,"revision":4,"plan":)" + plan(scene,false) + L"}");
    bridge.request(talk); // stale epoch and refused registration stay closed
    gate(true);
    bridge.request(LR"({"action":"stop"})");
    for (int i = 0; i < 400 && bridge.active(); ++i) { Sleep(5); bridge.poll(true); }
    bridge.key(id,chord);
    check(!failed && !registration && serial == 2 && !bridge.active(), "stale key or probe cleanup");

    render.mixer->discontinuity(mic2);
    render.missing = true;
    render.packets();
    render.missing = false;
    render.prime();
    render.packets();
    render.drift();
    std::cout << scene.name << " passed: " << render.checked << " stereo bus frames verified.\n";
}
} // namespace

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    try {
        for (const auto& scene : scenes) run(scene);
    } catch (const std::exception& error) {
        std::cerr << "Simulation failed: " << error.what() << '\n';
        return 1;
    }
}
