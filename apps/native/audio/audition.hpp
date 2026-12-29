// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "ambience.hpp"
#include "true_peak.hpp"
#include <atomic>
#include <optional>
#include <utility>
#include <vector>

namespace fw::audition {
constexpr unsigned length = 3 * rate;
constexpr double ceiling = ProgrammeLimiter::ceiling; // Independent of the mixer's dBFS limiter.
constexpr double tolerance = 0.5; // LU
enum class Problem { none, shortClip, silent, mismatch, invalid, cancelled,
                     noDuckPath, noRoomPath, noEchoPath, noEarlyPath };

struct Submix {
    struct Fader { double master = 0, target = 0; };
    std::array<Fader,5> levels{};
    bool protect = false;
    // Fixed Interview destinations, one-based A1 monitor, A2 programme,
    // A3 phone, A4 tablet. Never use a source label as an identity.
    unsigned listener = 2;
    DuckMode duck = DuckMode::off;
    std::optional<Room> room;
    std::optional<Echo> echo;
    std::optional<EarlyRoom> early;
    unsigned excluded() const noexcept;
    bool isolate(Matrix& copy) const noexcept;
    // Rescale only surviving sends that the effective plan already opened.
    bool apply(Matrix& copy) const noexcept;
};

struct ProgrammePeaks {
    double input = 0, output = 0, reduction = 0; // Before any A/B matching trim.
    unsigned listener = 2, excluded = 0;
    unsigned voiceKeys = 0;
    unsigned duckHz = 0;
    double duckReduction = 0;
    std::optional<WetResult<Room>> room;
    std::optional<WetResult<Echo>> echo;
    std::optional<WetResult<EarlyRoom>> early;
};

struct Clip {
    std::vector<Frame> samples;
    unsigned latency = 0; // Declared processing latency in frames, never an echo time.
    double original = 0, trim = 0, matched = 0, peak = 0;
    std::optional<ProgrammePeaks> programme;
    std::array<unsigned,48> envelope{}; // Sample peaks, per mille of full scale.
};
using Clips = std::array<Clip,3>; // Dry, current and candidate for the same listener.

class Comparison {
    Clips clips{};
    unsigned selected = 1;
public:
    Problem problem = Problem::invalid;
    Comparison() = default;
    explicit Comparison(Problem reason) : problem(reason) {}
    explicit Comparison(Clips&& matched) : clips(std::move(matched)), problem(Problem::none) {}
    const Clips& results() const noexcept { return clips; }
    bool select(unsigned index) noexcept;
    unsigned index() const noexcept { return selected; }
    std::span<const Frame> bus() const noexcept;
};

// All work is offline. A cancelled or invalid comparison exposes no sample span.
Comparison match(Clips clips, const std::atomic_bool& cancelled);
Comparison render(const Matrix& snapshot, const fx::Draft& candidate, const std::atomic_bool& cancelled,
                  const std::optional<Submix>& submix = {});
} // namespace fw::audition
