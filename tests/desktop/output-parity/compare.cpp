// SPDX-License-Identifier: AGPL-3.0-only
// Link this fixture once against each revision. Only the caller's sample
// buffer crosses the DLL boundary, never an engine type or an allocation.
#include "audio/mixer.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>

using namespace fw;
constexpr unsigned blocks = 160, outputs = 4, frames = blocks * outputs * period;
static_assert(rate == 48000 && period == 480 && sizeof(Frame) == 2 * sizeof(float));
using Block = std::array<Frame,period>;

#ifdef FW_PRIOR
extern "C" __declspec(dllexport) bool renderPrior(void* dest, size_t bytes, unsigned mode) {
#else
extern "C" __declspec(dllimport) bool renderPrior(void*, size_t, unsigned);
bool renderCurrent(void* dest, size_t bytes, unsigned mode) {
#endif
    if (bytes != frames * sizeof(Frame)) return false;
    Matrix mix{};
    mix.inputs = 5;
    mix.outputs = outputs;
    constexpr unsigned delayMs[] = {0,17,25,250};
    std::array<std::unique_ptr<SyncBank>,outputs> rings;
    for (unsigned j = 0; j < outputs; ++j) {
        for (unsigned i = 0; i < mix.inputs; ++i) {
            if ((i == 3 && j != 0) || (i == 1 && j == 2) || (i == 2 && j == 3)) continue;
            mix.sends[i][j] = {.45f,.35f};
        }
        if ((mode & 1) && delayMs[j]) {
            rings[j] = std::make_unique<SyncBank>();
            mix.alignment[j] = {delayMs[j] * (rate/1000), rings[j].get()};
        }
    }
    if (mode & 2) {
        fx::Draft delay;
        if (!delay.append(L"delay",0,0,std::array{23.,40.,24.}) ||
            !mix.effects.attach(fx::bus,1,delay) || !mix.effects.attach(1,3,delay)) return false;
        mix.modes[2] = BusMode::swap;
    }

    // Probe renders all buses but retains just one post-limiter tap. Restart
    // the same synthetic input clock for each tap and compare every sample.
    for (unsigned j = 0; j < outputs; ++j) {
        auto mixer = std::make_unique<Mixer>();
        Probe source;
        Block samples{};
        for (unsigned n = 0; n < blocks; ++n) {
            if (n == 0 || n == 60 || n == 105) mixer->apply(mix);
            if (n == 45 || n == 90) {
                auto muted = mix;
                if (n == 45) muted.sends[1] = {};
                else muted.sends = {};
                mixer->apply(muted);
            }
            source.tick(*mixer,mix.inputs,outputs,j,samples);
            bool heard = false;
            for (const auto s : samples) heard |= s.l != 0 || s.r != 0;
            if (n >= 90 && n < 105 && heard) return false;
            if ((n == 44 || n == 89 || n == 159) && !heard) return false;
            if (mixer->readMeters().resyncs) return false;
            const auto offset = (outputs * n + j) * period * sizeof(Frame);
            std::memcpy(static_cast<unsigned char*>(dest) + offset,samples.data(),period * sizeof(Frame));
        }
    }
    return true;
}

#ifndef FW_PRIOR
int main() {
    std::vector<Frame> before(frames), after(frames);
    constexpr auto bytes = frames * sizeof(Frame);
    for (unsigned mode = 0; mode < 4; ++mode) {
        std::cout << "alignment=" << (mode & 1) << " effects=" << (mode >> 1) << ' ';
        if (!renderPrior(before.data(),bytes,mode) || !renderCurrent(after.data(),bytes,mode)) {
            std::cerr << "Invalid render, mute, recovery or clock\n";
            return 1;
        }
        if (std::memcmp(before.data(),after.data(),bytes)) {
            std::cerr << "Output changed\n";
            return 2;
        }
        std::cout << frames << " identical stereo frames\n";
    }
}
#endif
