// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "mixer.hpp"
#include "voice_band.hpp"
#include <optional>

namespace fw::audition {
enum class DuckMode { off, full, mid500 };

// One-based Interview destinations. The OBS return may already include
// either guest via the programme. Apply this rule to audio AND control.
constexpr unsigned excludedInputs(unsigned listener) noexcept {
    constexpr unsigned phone = 1u<<1, tablet = 1u<<2, unverifiedReturn = 1u<<3;
    if (listener == 3) return phone | unverifiedReturn;
    if (listener == 4) return tablet | unverifiedReturn;
    return 0;
}

// Check the effective column again before accepting any preview state.
inline bool isolated(const Matrix& plan, unsigned listener) noexcept {
    if (plan.inputs!=5 || plan.outputs!=4 || !listener || listener>4) return false;
    const auto excluded = excludedInputs(listener);
    for (unsigned i=0; i<plan.inputs; ++i) {
        const auto f = plan.sends[i][listener-1];
        if ((excluded & (1u<<i)) && (f.l!=0 || f.r!=0)) return false;
    }
    return true;
}

// One private envelope per B render. Inputs 0..2 are local voice sends, 3
// is untrusted OBS, and 4 is the player. No detector signal enters the sum.
class MusicDuck {
public:
    static constexpr unsigned player = 4;
    explicit MusicDuck(unsigned listener, DuckMode mode = DuckMode::full)
        : destination(mode==DuckMode::full || mode==DuckMode::mid500 ? listener : 0) {
        if (mode==DuckMode::mid500) band.emplace();
    }

    static unsigned voices(const Matrix& plan, unsigned listener) noexcept {
        if (plan.inputs!=5 || plan.outputs!=4 || !listener || listener>4 ||
            !open(plan.sends[player][listener-1])) return 0;
        unsigned mask = 0;
        for (unsigned i=0; i<3; ++i)
            if (open(plan.sends[i][listener-1])) mask |= 1u<<i;
        return mask & ~excludedInputs(listener);
    }
    void beginMeasurement() noexcept { minimum = 1; }
    double reduction() const noexcept { return -20*std::log10(minimum); }

private:
    friend class fw::Mixer;
    static bool open(Frame f) noexcept { return f.l>0 || f.r>0; }
    bool begin(const Matrix& plan, unsigned output, std::size_t count) noexcept {
        if (output>=4 || output+1!=destination || !count || count>peak.size() ||
            !isolated(plan,destination)) return false;
        if (band) {
            band->flushTiny();
            for (unsigned i=0;i<3;++i)
                if (!open(plan.sends[i][output])) band->clearKey(i);
            if (!open(plan.sends[player][output])) {
                band->clearPlayer();
                gain = 1;
            }
        }
        std::fill_n(peak.begin(),count,0.f);
        return true;
    }
    void process(unsigned input, std::span<Frame> part) noexcept {
        if (input<3) {
            for (std::size_t n=0; n<part.size(); ++n) {
                const auto voice = band ? band->detect(input,part[n]) : part[n];
                peak[n] = std::max(peak[n],std::max(std::abs(voice.l),std::abs(voice.r)));
            }
        } else if (input==player) {
            // Stereo-linked 2:1 above -36 dBFS, maximum 12 dB attenuation.
            // One-pole gain time constants. With a closed key only release remains.
            constexpr double threshold = 0.015848931924611134, floor = 0.251188643150958;
            for (std::size_t n=0; n<part.size(); ++n) {
                const double target = peak[n]<=threshold ? 1.0 : std::max(floor,std::sqrt(threshold/peak[n]));
                gain += (target-gain)*(target<gain ? attack : release);
                minimum = std::min(minimum,gain);
                if (band) part[n] = band->cut(part[n],gain);
                else {
                    const float scale = static_cast<float>(gain);
                    part[n].l *= scale;
                    part[n].r *= scale;
                }
            }
        }
    }

    const unsigned destination;
    const double attack = 1-std::exp(-1/(rate*0.010)), release = 1-std::exp(-1/(rate*0.180));
    double gain = 1, minimum = 1;
    std::array<float,period> peak{};
    std::optional<VoiceBand> band;
};
} // namespace fw::audition
