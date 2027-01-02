// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Thin session adapter between per-listener provenance and hard latency
// compensation. It owns exactly two independent listener lanes; each lane
// has its own LatencyCompensatorBank, monotonic epoch and verified allowed
// input mask. There is no device, clock, file or allocation on process().
//
// A lane's allowed mask is derived only from a trusted ListenerConfig and
// a 5-bit caller mask: openMask & ~excludedMaskFor(listener). An excluded
// source, an old epoch or an unconfigured lane is refused before the bank
// is called, so no output is published on refusal.
//
// Updating one lane (configure, setOpenMask, beginEpoch) never touches the
// other lane's bank or history. Successful configure/setOpenMask/beginEpoch
// advance that lane's epoch and clear only that lane's bank history; failed
// updates leave its previous state and history untouched.
#include "latency_bank.hpp"
#include "listener_provenance.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace fw {

namespace listener_provenance {

// Validate the listener configuration and open mask, then remove the
// listener's fixed exclusions. Invalid listener/config/mask returns no
// value so callers fail closed.
inline std::optional<unsigned> verifiedAllowedMask(const ListenerConfig& config,
                                                   unsigned openMask) noexcept {
    if (!isTrusted(config) || openMask > kInputMask) return std::nullopt;
    const std::optional<unsigned> excluded = excludedMaskFor(config.listener);
    if (!excluded.has_value()) return std::nullopt;
    return openMask & ~*excluded & kInputMask;
}

} // namespace listener_provenance

class ListenerDelaySession {
public:
    static constexpr std::size_t kLaneCount = 2;
    using Epoch = std::uint64_t;

    // Install or replace one listener lane. Rejections (bad lane/config/
    // mask/plan, epoch exhaustion, bank budget/allocation failure) leave
    // the lane's prior configuration, epoch and history untouched.
    // On success the lane's bank receives the plan (clearing only its
    // history) and the lane epoch advances.
    bool configure(unsigned slot, const listener_provenance::ListenerConfig& config,
                   unsigned openMask, const LatencyAlignment::Plan& plan) {
        Lane* lane = laneFor(slot);
        if (!lane || !plan.ok()) return false;
        const auto allowed = listener_provenance::verifiedAllowedMask(config, openMask);
        if (!allowed.has_value()) return false;
        if (lane->epoch == std::numeric_limits<Epoch>::max()) return false; // Fail closed.
        if (!lane->bank.prepare(plan)) return false; // Transactional in the bank.
        lane->configured = true;
        lane->config = config;
        lane->openMask = openMask;
        lane->allowedMask = *allowed;
        ++lane->epoch;
        return true;
    }

    // Change one configured lane's caller open mask while keeping its
    // plan/delay. A real mask change clears only this lane's bank history
    // and advances its epoch; the other lane is untouched. An unchanged
    // mask is accepted as a no-op without clearing history.
    bool setOpenMask(unsigned slot, unsigned openMask) {
        Lane* lane = laneFor(slot);
        if (!lane || !lane->configured) return false;
        if (openMask == lane->openMask) return true;
        const auto allowed = listener_provenance::verifiedAllowedMask(lane->config, openMask);
        if (!allowed.has_value()) return false;
        if (lane->epoch == std::numeric_limits<Epoch>::max()) return false; // Fail closed.
        lane->openMask = openMask;
        lane->allowedMask = *allowed;
        lane->bank.reset();
        ++lane->epoch;
        return true;
    }

    // Start a new epoch for one configured lane without changing its
    // plan or masks: clears only this lane's bank history and invalidates
    // its previous epoch. The other lane is untouched.
    bool beginEpoch(unsigned slot) {
        Lane* lane = laneFor(slot);
        if (!lane || !lane->configured) return false;
        if (lane->epoch == std::numeric_limits<Epoch>::max()) return false; // Fail closed.
        lane->bank.reset();
        ++lane->epoch;
        return true;
    }

    // Process one edge of this listener's plan. The call is accepted only
    // for a configured lane, the current epoch, and a source bit present
    // in the verified allowed mask. Refusals publish nothing.
    bool process(unsigned slot, Epoch expectedEpoch,
                 listener_provenance::InputId source, unsigned from, unsigned to,
                 std::span<const Frame> input, std::span<Frame> output) noexcept {
        Lane* lane = laneFor(slot);
        if (!lane || !lane->configured) return false;
        if (lane->epoch != expectedEpoch) return false; // Stale, future or unbegun epoch.
        if (!sourceAllowed(*lane, source)) return false; // Excluded or unknown source.
        return lane->bank.process(lane->bank.generation(), from, to, input, output);
    }

    bool configured(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane && lane->configured;
    }
    Epoch epoch(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane ? lane->epoch : 0;
    }
    unsigned openMask(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane ? lane->openMask : 0;
    }
    unsigned allowedMask(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane ? lane->allowedMask : 0;
    }

private:
    struct Lane {
        bool configured = false;
        listener_provenance::ListenerConfig config{};
        unsigned openMask = 0;
        unsigned allowedMask = 0;
        Epoch epoch = 0;
        LatencyCompensatorBank bank;
    };

    Lane* laneFor(unsigned slot) noexcept {
        return slot < kLaneCount ? &lanes_[slot] : nullptr;
    }
    const Lane* laneFor(unsigned slot) const noexcept {
        return slot < kLaneCount ? &lanes_[slot] : nullptr;
    }

    static bool sourceAllowed(const Lane& lane, listener_provenance::InputId source) noexcept {
        const unsigned raw = static_cast<unsigned>(source);
        if (raw >= listener_provenance::kInputCount) return false;
        return (lane.allowedMask & (1u << raw)) != 0;
    }

    std::array<Lane, kLaneCount> lanes_{};
};

} // namespace fw
