// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "effects.hpp"
#include <cmath>
#include <numbers>

namespace fw::audition {

// A fixed, unity-at-centre bandpass at Q=1. Keep the poles fixed as the
// envelope changes. Only the amount of band removed from the player varies.
class VoiceBand {
public:
    static constexpr unsigned hz = 500;

    void clearKey(unsigned i) noexcept { keys[i] = {}; }
    void clearPlayer() noexcept { player = {}; }

    Frame detect(unsigned i, Frame key) noexcept {
        // Two cascaded sections limit how easily distant tones can trigger.
        return filter(keys[i][1],filter(keys[i][0],key));
    }
    Frame cut(Frame dry, double gain) noexcept {
        const auto band = filter(player,dry);
        if (gain==1) return dry;
        return {static_cast<float>(dry.l+(gain-1)*band.l),
                static_cast<float>(dry.r+(gain-1)*band.r)};
    }
    void flushTiny() noexcept {
        for (auto& key : keys) for (auto& stage : key) stage.flushTiny();
        player.flushTiny();
    }
private:
    // Transposed biquad with numerator b, 0, -b. Coefficients are computed
    // once for an enabled preview, outside the block loop.
    static constexpr double omega = 2*std::numbers::pi*hz/rate;
    const double alpha = 0.5*std::sin(omega);
    const double b = alpha/(1+alpha);
    const double feedback1 = 2*std::cos(omega)/(1+alpha);
    const double feedback2 = (alpha-1)/(1+alpha);

    struct State {
        double u=0, v=0;
        void flushTiny() noexcept {
            if (std::abs(u)<1e-25 && std::abs(v)<1e-25) u=v=0;
        }
    };
    struct Stereo {
        State l, r;
        void flushTiny() noexcept { l.flushTiny(); r.flushTiny(); }
    };
    float sample(State& s, float x) const noexcept {
        const double in=b*x, y=in+s.u;
        s.u=s.v+feedback1*y;
        s.v=feedback2*y-in;
        return static_cast<float>(y);
    }
    Frame filter(Stereo& s, Frame x) const noexcept {
        return {sample(s.l,x.l),sample(s.r,x.r)};
    }
    std::array<std::array<Stereo,2>,3> keys{};
    Stereo player{};
};
} // namespace fw::audition
