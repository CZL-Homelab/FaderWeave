// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-only, synthetic narrow adapter. It is never linked into a host,
// library or production bank and does not represent a real listener or
// audio device.
//
// It closes one cross-module seam between fw::listener_provenance's
// per-listener typed clock owner and fw::ObservedListenerDelaySession's
// matrix-observed lane owner: one scope owns exactly one trusted
// ListenerClock and references one observed-session lane. configure()
// always takes its trusted ListenerConfig from that clock, so a caller
// cannot configure one listener role under another clock identity.
// process() requires both the scope's current clock ticket (owner +
// generation) and its current observed lane ticket (owner + lane + epoch)
// to match exactly before forwarding; a foreign same-generation clock
// owner, a foreign session owner, cross-lane ticket, stale clock/lane
// generation or reset generation is refused without calling the peer lane
// or publishing output.
#include "audio/observed_listener_delay_session.hpp"

#include <cstdint>
#include <span>

namespace fw::synthetic_rnd {

class SyntheticListenerLaneScope {
public:
    using Clock = listener_provenance::ListenerClock;
    using ClockTicket = Clock::Ticket;
    using LaneTicket = ObservedListenerDelaySession::Ticket;
    using ControlVersion = ObservedListenerDelaySession::ControlVersion;
    using EdgeSourceBinding = ObservedListenerDelaySession::EdgeSourceBinding;

    SyntheticListenerLaneScope(unsigned listener,
                               ObservedListenerDelaySession& session,
                               unsigned slot) noexcept
        : clock_(listener, true, true), session_(session), slot_(slot) {}
    SyntheticListenerLaneScope(const SyntheticListenerLaneScope&) = delete;
    SyntheticListenerLaneScope& operator=(const SyntheticListenerLaneScope&) = delete;
    SyntheticListenerLaneScope(SyntheticListenerLaneScope&&) = delete;
    SyntheticListenerLaneScope& operator=(SyntheticListenerLaneScope&&) = delete;

    // Start a new clock generation. If the referenced lane is currently
    // configured, advance/reset that lane too so both paired tickets change
    // together; the old pair is refused from then on.
    bool beginClock() {
        clockTicket_ = clock_.begin();
        laneTicket_ = LaneTicket{};
        if (!clockTicket_.valid()) return false;
        if (session_.configured(slot_)) {
            if (!session_.beginEpoch(slot_)) return false;
            laneTicket_ = session_.currentTicket(slot_);
        }
        return true;
    }

    // Install or replace the referenced lane using only this clock's
    // trusted listener role and the observed Matrix snapshot. A rejected
    // command clears the scoped lane ticket; the observed adapter already
    // invalidates its own lane while leaving peers untouched.
    bool configure(ControlVersion controlVersion, const fw::Matrix& matrix,
                   const LatencyAlignment::Plan& plan,
                   std::span<const EdgeSourceBinding> bindings) {
        if (!clockTicket_.valid() || !clock_.trusted() ||
            clockTicket_.owner == 0 ||
            clockTicket_.generation != clock_.generation())
            return false;
        if (!session_.configure(slot_, controlVersion, matrix, clock_.config(),
                                plan, bindings)) {
            laneTicket_ = LaneTicket{};
            return false;
        }
        laneTicket_ = session_.currentTicket(slot_);
        return laneTicket_.valid() && laneTicket_.lane == slot_;
    }

    bool acceptFrames(const ClockTicket& clockTicket, std::uint64_t firstFrame,
                      std::uint64_t count, unsigned inputMask) {
        if (!clockTicket_.valid() || clockTicket != clockTicket_) return false;
        return clock_.accept(clockTicket, firstFrame, count, inputMask);
    }

    bool process(const ClockTicket& clockTicket, const LaneTicket& laneTicket,
                 listener_provenance::InputId source, unsigned from, unsigned to,
                 std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (!clockTicket_.valid() || clockTicket != clockTicket_ ||
            clockTicket.owner == 0 ||
            clockTicket.generation != clock_.generation() || !clock_.trusted())
            return false;
        if (!laneTicket_.valid() || laneTicket != laneTicket_ ||
            laneTicket.owner == 0 || laneTicket.lane != slot_)
            return false;
        if (session_.currentTicket(slot_) != laneTicket) return false;
        return session_.process(slot_, laneTicket, source, from, to, input, output);
    }

    const ClockTicket& clockTicket() const noexcept { return clockTicket_; }
    const LaneTicket& laneTicket() const noexcept { return laneTicket_; }
    unsigned listener() const noexcept { return clock_.listener(); }
    bool hasLaneTicket() const noexcept { return laneTicket_.valid(); }

private:
    Clock clock_;
    ObservedListenerDelaySession& session_;
    unsigned slot_ = 0;
    ClockTicket clockTicket_{};
    LaneTicket laneTicket_{};
};

} // namespace fw::synthetic_rnd
