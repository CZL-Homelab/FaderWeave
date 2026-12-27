// SPDX-License-Identifier: AGPL-3.0-only
// FaderWeave test peer for the separately obtained Hydra Mixer v0.8.8 source tree.
// No sessions, host devices, media playback or user profiles. Use only via prepare.mjs.
#include "remote/RemoteControl.h"
#include "state/Scenes.h"
#include <iostream>
#include <windows.h>

namespace hydra {
// Two independent, in-memory test signals. Each source has a different side
// so leakage can be measured separately, including when the other is enabled.
struct FaderWeaveProbe {
    static bool verify(Engine& e)
    {
        constexpr int samples = 128;
        std::array<float, samples> left {}, right {}, zero {};
        left.fill(0.125f);
        right.fill(0.25f);
        std::array<bool, kMaxBuses> open {};
        open[8] = true;
        auto& mic = e.inputs[1];
        auto& share = e.inputs[0];
        auto& chat = e.buses[8];
        share.route[0]->set(0);
        share.route[8]->set(1);
        for (int mask = 0; mask < 16; ++mask)
        {
            const bool mute = (mask & 1) != 0, solo = (mask & 2) != 0;
            const bool routed = (mask & 4) != 0, busMute = (mask & 8) != 0;
            mic.mute->set(mute);
            mic.solo->set(solo);
            mic.route[8]->set(routed);
            chat.mute->set(busMute);
            // Discard the transition ramps and inspect a settled block.
            for (int pass = 0; pass < 5; ++pass)
            {
                std::fill_n(chat.l.begin(), samples, 0.0f);
                std::fill_n(chat.r.begin(), samples, 0.0f);
                e.processStrip(mic, left.data(), zero.data(), samples, solo, false, false, open);
                e.processStrip(share, zero.data(), right.data(), samples, solo, false, false, open);
                e.processBus(chat, samples, false, true);
            }
            const float expectedL = !busMute && routed && (solo || !mute) ? 0.125f : 0.0f;
            const float expectedR = !busMute && !solo ? 0.25f : 0.0f;
            for (int i = 0; i < samples; ++i)
            {
                if (!(std::abs(chat.l[i] - expectedL) < 1.0e-5f && std::abs(chat.r[i] - expectedR) < 1.0e-5f))
                {
                    std::cerr << "Unexpected DSP sample at mask " << mask << std::endl;
                    return false;
                }
            }
        }
        return true;
    }
};
} // namespace hydra

int main(int argc, char** argv)
{
    const bool stepped = argc == 3 && juce::String(argv[2]) == "--steps";
    if (argc != 2 && !stepped) return 2;
    const int port = juce::String(argv[1]).getIntValue();
    if (port < 1024 || port > 65535) return 2;
    juce::ScopedJuceInitialiser_GUI pump;
    auto engine = std::make_unique<hydra::Engine>();
    auto& e = *engine;
    if (e.getDeviceTypes().size() != 0 || e.getMasterDevice() != nullptr) return 3;
    if (!hydra::FaderWeaveProbe::verify(e)) return 8;
    std::cout << "DSP 16" << std::endl;
    e.inputs[0].route[0]->set(1);
    e.inputs[0].route[8]->set(0);
    e.buses[8].mute->set(0);
    auto& mic = e.inputs[1];
    mic.mute->set(0);
    mic.solo->set(0);
    mic.name = "Voice";
    mic.source.kind = hydra::IoTarget::Kind::Virtual;
    mic.source.virtualIndex = 1;
    mic.route[0]->set(0);
    mic.route[8]->set(1);
    e.inputs[0].source.kind = hydra::IoTarget::Kind::Virtual;
    e.inputs[0].name = "Playback";
    e.buses[8].name = "Chat";
    hydra::SceneBank scenes(e);
    scenes.addFromMixer("Lab");
    hydra::RemoteControl remote(e, scenes);
    remote.nameProvider = [] { return juce::String("Test peer"); };
    juce::String error;
    const auto code = hydra::remote::Server::newCode();
    if (!remote.apply(true, port, code, error, true)) return 4;
    // Only the parent test reads this pipe. Each run has a fresh, ephemeral code.
    std::cout << "READY " << code.toStdString() << std::endl;
    int frame = 0;
    for (int n = 0; n < 750; ++n)
    {
        if (!juce::MessageManager::getInstance()->runDispatchLoopUntil(40)) return 5;
        if (hydra::Meter::remoteUsers.load() == 0) continue;
        // In the browser test, advance only after both readers have inspected the
        // current stage. Keep pumping Remote, status and meters while waiting.
        if (stepped && (frame == 9 || frame == 29 || frame == 59 || frame == 79))
        {
            const auto pipe = GetStdHandle(STD_INPUT_HANDLE);
            DWORD available = 0;
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return 9;
            if (!available)
            {
                e.inputs[frame < 45 ? 1 : 0].meter.push(0.5f, 0.25f);
                continue;
            }
            char step = 0;
            DWORD count = 0;
            if (!ReadFile(pipe, &step, 1, &count, nullptr) || count != 1 || step != '+') return 10;
        }
        ++frame;
        if (frame == 10) mic.mute->set(1);
        if (frame == 20) mic.solo->set(1);
        if (frame == 30) mic.name = "Renamed";
        if (frame == 45 && !e.reorderChannels(hydra::Engine::Group::inputs, {1,0,2,3,4,5,6,7})) return 6;
        auto& current = e.inputs[frame < 45 ? 1 : 0];
        current.meter.push(0.5f, 0.25f);
        if (frame == 60) scenes.recall(0);
        if (frame == 80) break;
    }
    return frame >= 80 ? 0 : 7;
}
