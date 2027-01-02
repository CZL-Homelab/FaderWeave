// SPDX-License-Identifier: AGPL-3.0-only
// Native denoise bypass, reset, route-isolation and malformed-input probe.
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
#include <limits>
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

Matrix chain(double range) {
    Matrix m;
    m.inputs = m.outputs = 1;
    m.sends[0][0] = {1, 1};
    fx::Draft draft;
    const std::array<double, 2> noise{-40, range};
    const std::array<double, 3> delay{50, 0, 100};
    check(draft.append(L"denoise", 0, 0, noise), "valid chain denoise instruction");
    check(draft.append(L"delay", 1, 0, delay), "valid chain delay instruction");
    check(m.effects.attach(0, 0, draft), "attach chain");
    return m;
}

void applyCoalesced(Mixer& mixer, Matrix& control, const Matrix& next) {
    Matrix pending = control;
    pending.replace(next);
    Matrix applied = pending;
    control = pending;
    control.restart = {};
    mixer.apply(applied);
}

void bypassContinuity() {
    const auto active = plan(20), bypass = plan(0);
    auto mixer = std::make_unique<Mixer>();
    Matrix control = active;
    mixer->apply(control);
    Block input, output;
    input.fill({0.2f, 0});
    // Prime the route FIFO and let all send ramps settle.
    for (int i = 0; i < 12; ++i) render(*mixer, input, output);
    for (const auto s : output)
        check(std::abs(s.l - 0.2f) < 1e-5f && s.r == 0, "denoise fixture route warm");

    applyCoalesced(*mixer, control, bypass);
    for (int i = 0; i < 4; ++i) {
        render(*mixer, input, output);
        for (const auto s : output)
            check(s.l == input[0].l && s.r == 0,
                  "denoise bypass keeps the dry path continuous without a gap");
    }

    // A local denoise bypass must clear only the denoise state. The
    // neighboring delay history continues instead of being flushed.
    auto chainMixer = std::make_unique<Mixer>();
    Matrix chainControl = chain(20);
    chainMixer->apply(chainControl);
    input.fill({0.1f, 0});
    for (int i = 0; i < 20; ++i) render(*chainMixer, input, output);
    check(output.back().l > 0.05f, "chain delay history is running before bypass");
    applyCoalesced(*chainMixer, chainControl, chain(0));
    for (int i = 0; i < 3; ++i) render(*chainMixer, input, output);
    check(output.back().l > 0.05f,
          "local denoise bypass preserves the neighboring delay history");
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
Matrix routes(double range0, double range1, bool open0 = true, bool open1 = true,
              double threshold0 = -40, double threshold1 = -40) {
    Matrix m;
    m.inputs = m.outputs = 2;
    if (open0) m.sends[0][0] = {1, 1};
    if (open1) m.sends[1][1] = {1, 1};
    fx::Draft left, right;
    const std::array<double, 2> p0{threshold0, range0}, p1{threshold1, range1};
    check(left.append(L"denoise", 0, 0, p0), "valid left denoise instruction");
    check(right.append(L"denoise", 0, 0, p1), "valid right denoise instruction");
    check(m.effects.attach(0, 0, left), "attach left denoise route");
    check(m.effects.attach(1, 1, right), "attach right denoise route");
    return m;
}

// Mirror Session::run: coalesce through Matrix::replace before handing a plan
// to the audio thread, then clear transient restart flags in the control copy.
void applyRoutes(Mixer& mixer, Matrix& control, const Matrix& next) {
    Matrix pending = control;
    pending.replace(next);
    Matrix applied = pending;
    control = pending;
    control.restart = {};
    mixer.apply(applied);
}

void feedRoutes(Mixer& mixer, Frame a, Frame b, unsigned blocks, Block& outA, Block& outB) {
    Block inA, inB;
    inA.fill(a);
    inB.fill(b);
    for (unsigned i = 0; i < blocks; ++i) {
        mixer.capture(0, inA);
        mixer.capture(1, inB);
        mixer.render(0, outA);
        mixer.render(1, outB);
    }
}

void routeIsolationAndMute() {
    const auto stable = routes(20, 20);
    check(!fx::rewired(stable.effects.rack(0, 0),
                       routes(14, 20, true, true, -38).effects.rack(0, 0)),
          "nonzero denoise parameter edits stay off the bypass boundary");

    auto mixer = std::make_unique<Mixer>();
    Matrix control = stable;
    mixer->apply(control);
    Block outA, outB;
    // Two distinct synthetic sources: left-only and right-only room tone.
    feedRoutes(*mixer, {0.001f, 0}, {0, 0.001f}, 55, outA, outB);
    feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 20, outA, outB);
    check(outA.back().l > 0.0025f, "route A learned its quiet floor");
    check(outB.back().r > 0.0025f, "route B learned its quiet floor");

    // Continuous nonzero parameter edits on one source must not clear either
    // route or enter the zero-range bypass path.
    for (const auto& next : {routes(18, 20, true, true, -38),
                             routes(14, 20, true, true, -36),
                             routes(10, 20, true, true, -35)}) {
        applyRoutes(*mixer, control, next);
        feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 8, outA, outB);
    }
    feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 12, outA, outB);
    check(outA.back().l > 0.0025f, "nonzero continuous edits kept route A history");
    check(outB.back().r > 0.0025f, "editing route A did not reset route B");

    // Bypassing A is bit-exact and must leave B's learned history alone.
    applyRoutes(*mixer, control, routes(0, 20, true, true, -35));
    feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 20, outA, outB);
    check(outA.back().l == 0.003f && outA.back().r == 0,
          "route A bypass is bit-exact while route B is live");
    check(outB.back().r > 0.0025f, "bypassing route A left route B learned");

    // Reopening A starts from fresh history; B is untouched.
    applyRoutes(*mixer, control, routes(20, 20));
    feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 20, outA, outB);
    check(std::isfinite(outA.back().l) && outA.back().l > 0.0001f && outA.back().l < 0.0018f,
          "reopened route A relearns instead of reusing bypass-era history");
    check(outB.back().r > 0.0025f, "reopening route A did not reset route B");

    // Muting A closes only that route. Editing its parked rack while muted
    // must not reset the isolated live route B.
    applyRoutes(*mixer, control, routes(20, 20, false, true));
    feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 20, outA, outB);
    for (const auto s : outA) check(s.l == 0 && s.r == 0, "muted route A stays silent");
    check(outB.back().r > 0.0025f, "muting route A left route B learned");

    applyRoutes(*mixer, control, routes(12, 20, false, true, -35));
    applyRoutes(*mixer, control, routes(9, 20, false, true, -34));
    feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 12, outA, outB);
    for (const auto s : outA) check(s.l == 0 && s.r == 0, "muted route edits stay silent");
    check(outB.back().r > 0.0025f, "editing muted route A did not reset route B");

    applyRoutes(*mixer, control, routes(20, 20));
    feedRoutes(*mixer, {0.003f, 0}, {0, 0.003f}, 20, outA, outB);
    check(std::isfinite(outA.back().l) && outA.back().l > 0.0001f && outA.back().l < 0.0018f,
          "reopened muted route A starts fresh");
    check(outB.back().r > 0.0025f, "reopening muted route A did not reset route B");
}


void coalescedMuteWithLocalBypass() {
    const auto build = [](double rangeA, bool openA) {
        Matrix m;
        m.inputs = m.outputs = 2;
        if (openA) m.sends[0][0] = {1, 1};
        m.sends[1][1] = {1, 1};
        fx::Draft a, b;
        const std::array<double, 2> noiseA{-40, rangeA};
        const std::array<double, 6> comp{-12, 4, 0, 100, 0, 0};
        check(a.append(L"denoise", 0, 0, noiseA) && a.append(L"compressor", 1, 0, comp),
              "valid A denoise and compressor");
        check(b.append(L"compressor", 0, 0, comp), "valid B compressor");
        check(m.effects.attach(0, 0, a) && m.effects.attach(1, 1, b),
              "attach independent denoise/meter routes");
        return m;
    };
    const auto active = build(20, true), bypass = build(0, true), closed = build(20, false);
    const auto compA = active.effects.rack(0, 0)[1].slot;
    const auto compB = active.effects.rack(1, 1)[0].slot;
    check(compA != compB, "independent compressor slots");
    auto mixer = std::make_unique<Mixer>(), reference = std::make_unique<Mixer>();
    Matrix control = active;
    mixer->apply(active);
    reference->apply(active);
    Block inA, inB, outA, outB, refA, refB, zero{};
    inA.fill({0.4f, 0});
    inB.fill({0, 0.4f});
    const auto tick = [&](Mixer& run, const Block& a, const Block& b, Block& out, Block& other) {
        run.capture(0, a);
        run.capture(1, b);
        run.render(0, out);
        run.render(1, other);
    };
    for (int i = 0; i < 6; ++i) tick(*mixer, inA, inB, outA, outB);
    const auto warm = mixer->readMeters();
    check(warm.fxCompressor[compA].live && warm.fxCompressor[compB].live,
          "both compressor readings warm before coalesced boundary");
    const float expectedB = warm.fxCompressor[compB].gain;
    // Refill the last-block meter snapshot before applying without a render.
    for (int i = 0; i < 2; ++i) tick(*mixer, inA, inB, outA, outB);

    // Close/reopen A and toggle its local denoise bypass in one update. The
    // route privacy boundary must still flush A's FIFO, compressor state and
    // meter while B's live reading survives exactly.
    auto pending = control;
    pending.replace(closed);
    pending.replace(bypass);
    mixer->apply(pending);
    control = pending;
    control.restart = {};
    auto after = mixer->readMeters();
    check(!after.fxCompressor[compA].live,
          "coalesced close/reopen plus local bypass clears A compressor reading");
    check(after.fxCompressor[compB].live &&
          std::bit_cast<std::uint32_t>(after.fxCompressor[compB].gain) ==
              std::bit_cast<std::uint32_t>(expectedB),
          "coalesced A boundary preserves B compressor reading bit-exactly");
    mixer->capture(0, zero);
    mixer->capture(1, inB);
    mixer->render(0, outA);
    mixer->render(1, outB);
    for (const auto s : outA) check(s.l == 0 && s.r == 0,
        "coalesced close/reopen plus local bypass emits no stale FIFO audio");
    reference->capture(0, inA);
    reference->capture(1, inB);
    reference->render(0, refA);
    reference->render(1, refB);

    // A plain local bypass on the reopened route keeps its own neighboring
    // compressor reading and the independent route reading live.
    for (int i = 0; i < 6; ++i) tick(*mixer, inA, inB, outA, outB);
    auto reopened = control;
    reopened.replace(bypass);
    mixer->apply(reopened);
    control = reopened;
    control.restart = {};
    after = mixer->readMeters();
    check(after.fxCompressor[compA].live && after.fxCompressor[compB].live,
          "local denoise bypass preserves neighboring and remote compressor readings");
}

void nonFiniteInputRecovery() {
    const auto active = plan(20);
    const auto rack = active.effects.rack(0, 0);
    auto engine = std::make_unique<fx::Engine>();
    Block block;
    block.fill({0, 0});
    block[1] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()};
    block[2] = {-std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()};
    block[3] = {std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
    engine->process(rack, block);
    for (const auto s : block)
        check(std::isfinite(s.l) && std::isfinite(s.r) &&
              std::abs(s.l) <= 65536.f && std::abs(s.r) <= 65536.f,
              "denoise output stays finite on malformed input");
    for (int i = 0; i < 10; ++i) {
        block.fill({0.05f, 0});
        engine->process(rack, block);
    }
    check(std::isfinite(block.back().l) && block.back().l > 0.04f,
          "denoise recovers after malformed input instead of staying silent");

    Frame direct{std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::infinity()};
    engine->process({}, {&direct, 1});
    check(direct.l == 0 && direct.r == 0, "empty rack sanitizes malformed input");
}

} // namespace

int main() {
    bypassAndReopen();
    coalescedBypassAndReopen();
    bypassFromStart();
    engineBypassReset();
    bypassContinuity();
    oneSidedStereo();
    routeIsolationAndMute();
    coalescedMuteWithLocalBypass();
    nonFiniteInputRecovery();
    std::cout << "native denoise boundary: ok\n";
    return 0;
}
