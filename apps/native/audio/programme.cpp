// SPDX-License-Identifier: AGPL-3.0-only
#include "programme.hpp"
#include <algorithm>
#include <cmath>

namespace fw {
namespace {
static_assert(rate == 48000, "K weighting coefficients are specific to 48 kHz");
constexpr unsigned hop = rate / 10;
double lufs(double energy) noexcept { return -0.691 + 10 * std::log10(energy); }

std::optional<double> loudness(double energy) noexcept {
    if (energy <= 1e-14) return {};
    return lufs(energy);
}

unsigned bin(double level) noexcept {
    return static_cast<unsigned>(std::clamp(std::floor((level + 70) * 100), 0., 8000.));
}
} // namespace

// ITU-R BS.1770-5 Annex 1, tables 1 and 2. Two transposed direct form II
// sections per channel, with no extra normalization on the high-pass section.
double ProgrammeMeter::Filter::weight(double s) noexcept {
    const double a = 1.53512485958697 * s + x1;
    x1 = -2.69169618940638 * s + 1.69065929318241 * a + x2;
    x2 = 1.19839281085285 * s - 0.73248077421585 * a;
    const double b = a + y1;
    y1 = -2 * a + 1.99004745483398 * b + y2;
    y2 = a - 0.99007225036621 * b;
    return b;
}

ProgrammeMeter::ProgrammeMeter(unsigned epoch) noexcept {
    result.epoch = epoch;
}

void ProgrammeMeter::peaks(Frame frame) noexcept {
    sample = std::max(sample, std::max(std::abs(frame.l), std::abs(frame.r)));
    interpolated = std::max(interpolated,detector.push(frame));
}

void ProgrammeMeter::publish() noexcept {
    if (sample > 0) result.sample = 20 * std::log10(double(sample));
    const auto peak = std::max(sample, interpolated);
    if (peak > 0) result.truePeak = 20 * std::log10(double(peak));
    powers[result.ticks % powers.size()] = power / hop;
    ++result.ticks;
    power = 0;
    filled = 0;
    if (result.ticks < 4) return;
    // Re-sum the bounded windows to avoid drift from subtracting old samples.
    if (result.ticks >= powers.size()) {
        double sum = 0;
        for (const auto value : powers) sum += value;
        result.shortTerm = loudness(sum / powers.size());
    }
    double block = 0;
    for (unsigned i = 1; i <= 4; ++i)
        block += powers[(result.ticks + powers.size() - i) % powers.size()];
    block *= 0.25;
    result.momentary = loudness(block);
    if (!result.momentary || *result.momentary <= -70) return;
    accepted.add(block);
    bins[bin(*result.momentary)].add(block);
    const double threshold = accepted.sum / double(accepted.count) * 0.1;
    unsigned first = bin(lufs(threshold));
    // The boundary bin is the only approximation. Compare its mean to the
    // unrounded gate. All other bins are wholly included or excluded.
    if (bins[first].sum <= threshold * double(bins[first].count)) ++first;
    Energy gated;
    for (unsigned i = first; i < bins.size(); ++i) {
        gated.count += bins[i].count;
        gated.sum += bins[i].sum;
    }
    if (gated.count) result.integrated = loudness(gated.sum / double(gated.count));
}

std::optional<double> ProgrammeMeter::finishPeak() noexcept {
    if (result.incomplete) return {};
    for (unsigned i = 0; i < TruePeakDetector::taps; ++i) peaks({});
    const float peak = std::max(sample, interpolated);
    if (peak > 0) return 20 * std::log10(double(peak));
    return {};
}

void ProgrammeMeter::gap() noexcept {
    const unsigned epoch = result.epoch;
    result = {};
    result.epoch = epoch;
    result.incomplete = true;
}

void ProgrammeMeter::consume(std::span<const Frame> frames, std::uint64_t offset) noexcept {
    if (result.incomplete) return;
    if (expected && offset != *expected) return gap();
    expected = offset + frames.size();
    for (const auto s : frames) {
        if (!std::isfinite(s.l) || !std::isfinite(s.r)) return gap();
        peaks(s);
        const double l = left.weight(s.l), r = right.weight(s.r);
        power += l*l + r*r;
        if (++filled == hop) publish();
    }
}
} // namespace fw
