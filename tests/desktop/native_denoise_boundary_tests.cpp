// SPDX-License-Identifier: AGPL-3.0-only
// Native denoise bypass, reset and stereo-isolation boundary probe.
// Compile directly with g++:
//   g++ -std=c++20 -Iapps/native tests/desktop/native_denoise_boundary_tests.cpp
//       apps/native/audio/effects.cpp apps/native/audio/mixer.cpp
//       apps/native/audio/ambience.cpp apps/native/audio/audition.cpp
//       apps/native/audio/short_ir.cpp apps/native/audio/true_peak.cpp
//       apps/native/audio/programme.cpp -o native_denoise_boundary_tests
#include "audio/mixer.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>

using namespace fw;

namespace {
using Block = std::array<Frame, period>;

void check(bool pass, const char* what) {
    if (!pass) {
        std::cerr << "FAIL: " << what << '\n';
        std::exit(1);
    }
}

Matrix plan(double range) {
    Matrix m;
    m.inputs = m.outputs = 1;
    m.sends[0][0] = {1, 1};
    fx::Draft draft;
    const std::array<double, 2> params{-40, range};
    check(draft.append(L"denoise", 0, 0, params), "valid denoise instruction");
    check(m.effects.attach(0, 0, draft), "attach denoise rack");
    return m;
}

void render(Mixer& mixer, const Block& input, Block& output) {
    mixer.capture(0, input);
    mixer.render(0, output);
}

void feedConstant(Mixer& mixer, Frame value, unsigned blocks) {
    Block input, output;
    input.fill(value);
    for (unsigned i = 0; i < blocks; ++i) render(mixer, input, output);
}

Frame finishConstant(Mixer& mixer, Frame value, unsigned blocks) {
    Block input, output;
    input.fill(value);
    for (unsigned i = 0; i < blocks; ++i) render(mixer, input, output);
    return output.back();
}

Frame pattern(unsigned index) {
    return {static_cast<float>((index % 17) + 1) / 64,
            -static_cast<float>((index % 13) + 1) / 64};
}

void assertBypassExact(Mixer& mixer) {
    Block input, output;
    for (unsigned i = 0; i < period; ++i) input[i] = pattern(i);
    // Prime the route and let any post-switch gain ramp settle.
    for (int i = 0; i < 10; ++i) render(mixer, input, output);
    check(std::memcmp(output.data(), input.data(), sizeof(Block)) == 0,
          "range zero denoise bypass is bit-exact");
}

void learnQuietFloor(Mixer& mixer) {
    // Half a second of quiet room tone completes the denoise training window.
    feedConstant(mixer, {0.001f, 0}, 55);
}

void bypassAndReopen() {
    const auto active = plan(20), bypass = plan(0);
    check(fx::rewired(active.effects.rack(0, 0), bypass.effects.rack(0, 0)),
          "range zero denoise is a bypass boundary");

    auto mixer = std::make_unique<Mixer>();
    mixer->apply(active);
    learnQuietFloor(*mixer);

    mixer->apply(bypass);
    assertBypassExact(*mixer);

    mixer->apply(active);
    const Frame reopened = finishConstant(*mixer, {0.003f, 0}, 20);
    check(std::isfinite(reopened.l), "reopened denoise output finite");
    check(reopened.l > 0.0001f && reopened.l < 0.0018f,
          "reopened denoise relearns instead of reusing the old floor");
}

void coalescedBypassAndReopen() {
    const auto active = plan(20), bypass = plan(0);
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(active);
    learnQuietFloor(*mixer);

    // The off state is fully replaced before the audio thread renders.
    auto pending = active;
    pending.replace(bypass);
    pending.replace(active);
    mixer->apply(pending);
    const Frame reopened = finishConstant(*mixer, {0.003f, 0}, 20);
    check(std::isfinite(reopened.l), "coalesced reopen output finite");
    check(reopened.l > 0.0001f && reopened.l < 0.0018f,
          "coalesced bypass/reopen discards the old denoise history");
}

void bypassFromStart() {
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(plan(0));
    assertBypassExact(*mixer);
}

void engineBypassReset() {
    const auto active = plan(20), bypass = plan(0);
    auto engine = std::make_unique<fx::Engine>();
    Block block;
    for (int i = 0; i < 55; ++i) {
        block.fill({0.001f, 0});
        engine->process(active.effects.rack(0, 0), block);
    }
    block.fill({0.3f, -0.2f});
    engine->process(bypass.effects.rack(0, 0), block);
    for (const auto s : block)
        check(s.l == 0.3f && s.r == -0.2f, "engine range zero bypass is bit-exact");
    for (int i = 0; i < 20; ++i) {
        block.fill({0.003f, 0});
        engine->process(active.effects.rack(0, 0), block);
    }
    check(block.back().l > 0.0001f && block.back().l < 0.0018f,
          "engine bypass/reopen starts from fresh denoise history");
}

void oneSidedStereo() {
    const auto active = plan(20);
    for (const bool left : {true, false}) {
        auto mixer = std::make_unique<Mixer>();
        mixer->apply(active);
        Block input, output;
        bool silent = true, activeSignal = false;
        for (unsigned n = 0; n < 80; ++n) {
            for (unsigned k = 0; k < period; ++k) {
                const float magnitude = (n * period + k) % 97 == 0 ? 0.05f : 0.002f;
                input[k] = left ? Frame{magnitude, 0} : Frame{0, magnitude};
            }
            render(*mixer, input, output);
            for (const auto s : output) {
                const float other = left ? s.r : s.l;
                if (other != 0.0f) silent = false;
                if ((left ? s.l : s.r) != 0.0f) activeSignal = true;
            }
        }
        check(silent, "one-sided denoise keeps the silent stereo side exact zero");
        check(activeSignal, "one-sided denoise keeps the active stereo side live");
    }
}
} // namespace

int main() {
    bypassAndReopen();
    coalescedBypassAndReopen();
    bypassFromStart();
    engineBypassReset();
    oneSidedStereo();
    std::cout << "native denoise boundary: ok\n";
    return 0;
}
