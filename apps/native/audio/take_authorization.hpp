// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Multitrack take-authorization gate: the decision layer above the
// Recorder's single-bus generation ticket.
//
// Header-only, device-free and sample-free. This model decides only
// whether a take may be armed, begun and have frames accepted, and
// records the last successfully finished plan as read-only history.
// It opens no files, devices or permissions, holds no threads, and
// makes no claim about any permission UI. A future live integration
// must still open a reviewed sink, verify equal timestamps and
// recover partial data with disposable sinks before any device trial.
//
// Every rejection leaves the machine exactly in its previous state:
// all validation runs before any mutation, and no partial arm is
// ever recorded. Generations and ticket serials are monotonic and
// are never reused, even for an armed take that is stopped before
// it runs, and even after a failure. They are only unique per
// gate, though: two independent TakeAuthorization instances both
// issue generation 1 / serial 1 for their first take. Every issued
// ticket therefore also carries the issuer identity of the gate
// that issued it (non-zero, never reused in this process), so a
// ticket from a foreign gate can never satisfy this gate's
// (generation, serial) check by coincidence.
//
// Approval source is exactly one value: LocalForeground. Scene,
// Phone, Macro and Reconnect are distinct sources and are always
// rejected. A take is bound to the generation allocated when it was
// armed; begin() and every accept() must present that binding.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fw::take_authorization {

// Mirrors fw::kMaxMultiTracks: a multitrack take has 1..3 stems.
inline constexpr std::size_t kMaxTakeTracks = 3;
// Bounded frame ceiling for one take, mirroring MultiTrack's
// kMultiTrackCapacityFrames and the stem-clock research model.
inline constexpr std::uint32_t kMaxTakeFrames = 65536;
// Only the most recent destinations are remembered. Once full, the
// oldest entry is evicted, so the history stays bounded.
inline constexpr std::size_t kDestinationHistoryCapacity = 64;
// Destination ids are short, opaque, safe basenames (see
// isSafeDestinationId): no extension requirement, but no path form.
inline constexpr std::size_t kMaxDestinationLength = 64;

enum class TakeSource : unsigned {
    LocalForeground = 0,
    Scene = 1,
    Phone = 2,
    Macro = 3,
    Reconnect = 4,
};

enum class TakeState : unsigned {
    Stopped = 0,
    Armed = 1,
    Running = 2,
    Finished = 3,
    Failed = 4,
};

// Stable rejection codes. Every failed call returns one of these and
// changes no state; only fail() (a Running fault) stores a code in
// status(), and stop() clears it.
enum class TakeError : unsigned {
    none = 0,
    wrong_state,          // Call not allowed from the current state.
    not_armed,             // begin() before any valid arm.
    wrong_source,          // Approval source is not LocalForeground.
    unconfirmed,           // Foreground confirmation was not explicit.
    wrong_generation,      // Expected / armed generation mismatch.
    generation_exhausted,  // Generation or serial space exhausted.
    roster_empty,          // No tracks in the roster.
    roster_too_many,       // More tracks than kMaxTakeTracks.
    roster_duplicate,      // The same track kind appears twice.
    roster_unreviewed,     // A track was not explicitly reviewed.
    roster_unknown_kind,   // A track kind outside the fixed set.
    destination_empty,     // No destination id.
    destination_too_long,  // Destination id above kMaxDestinationLength.
    destination_path_like, // Separators, drive/ADS form, unsafe chars.
    destination_reserved,  // Windows reserved device name (CON, NUL, ...).
    destination_duplicate, // Destination already used by an armed take.
    stale_ticket,          // accept() ticket is not the current ticket.
    bad_frame_count,       // Zero frames, or past kMaxTakeFrames.
    fault,                 // Generic fault reported through fail().
};

inline constexpr bool isValidSource(TakeSource source) noexcept {
    return static_cast<unsigned>(source) <= static_cast<unsigned>(TakeSource::Reconnect);
}

// Fixed stem kinds, mirroring the programme / host / guest stems
// modelled by the stem clock. A cast value outside this set is an
// unknown kind and is rejected.
enum class TrackKind : unsigned {
    Programme = 0,
    Host = 1,
    Guest = 2,
};

inline constexpr bool isValidTrackKind(TrackKind kind) noexcept {
    return static_cast<unsigned>(kind) <= static_cast<unsigned>(TrackKind::Guest);
}

struct TakeTrack {
    TrackKind kind = TrackKind::Programme;
    bool reviewed = false; // Must be explicitly true for every track.

    static constexpr TakeTrack unreviewed(TrackKind track) noexcept {
        return TakeTrack{track, false};
    }
    static constexpr TakeTrack reviewedTrack(TrackKind track) noexcept {
        return TakeTrack{track, true};
    }
};

struct ArmRequest {
    TakeSource source = TakeSource::LocalForeground;
    bool foregroundConfirmed = false; // Must be explicitly true.
    std::span<const TakeTrack> roster{}; // Ordered; 1..kMaxTakeTracks.
    std::string destination; // Safe destination id; must be new.
    std::uint64_t expectedGeneration = 0; // Must equal nextGeneration().
};

struct TakePlan {
    std::uint64_t generation = 0;
    std::array<TakeTrack, kMaxTakeTracks> tracks{};
    std::size_t trackCount = 0;
    std::string destination;
    TakeSource source = TakeSource::LocalForeground;
    bool foregroundConfirmed = false;

    std::span<const TakeTrack> roster() const noexcept {
        return std::span<const TakeTrack>(tracks.data(), trackCount);
    }
    bool operator==(const TakePlan&) const = default;
};

// Ticket issued only by a successful begin(). It binds one running
// take to (issuer, generation, serial); neither generation nor
// serial is ever reused by the issuing gate, and the issuer is
// unique per TakeAuthorization instance, so the triple uniquely
// names one take among independent gates that happen to share a
// generation and serial. Equality (and therefore every accept()
// check) compares all three fields. valid() still only requires
// generation and serial: a fabricated ticket with issuer 0 is
// structurally valid for staging-only use, but it can never equal
// a gate-issued ticket, whose issuer is always non-zero.
struct TakeTicket {
    std::uint64_t generation = 0;
    std::uint64_t serial = 0;
    std::uint64_t issuer = 0; // Issuing TakeAuthorization; 0 = unissued.

    bool valid() const noexcept { return generation != 0 && serial != 0; }
    bool operator==(const TakeTicket&) const = default;
};

// Stable name of the gate/generation that owns one take: the issuer
// identity distinguishes independent gates that both allocate the same
// generation number. This is an observation label, not a file
// provenance proof or a hardware clock.
struct TakeOwnerIdentity {
    std::uint64_t issuer = 0;
    std::uint64_t generation = 0;

    bool valid() const noexcept { return issuer != 0 && generation != 0; }
    bool operator==(const TakeOwnerIdentity&) const = default;
};

struct TakeResult {
    bool ok = false;
    TakeError error = TakeError::none;
};

struct BeginResult {
    bool ok = false;
    TakeError error = TakeError::none;
    TakeTicket ticket{};
};

struct TakeStatus {
    TakeState state = TakeState::Stopped;
    TakeError lastError = TakeError::none;
    std::uint64_t issuer = 0;          // This gate's issuer identity.
    std::uint64_t generation = 0;      // Last issued generation; 0 = none.
    std::uint64_t nextGeneration = 1;  // Generation the next arm expects.
    std::uint64_t acceptedFrames = 0;  // Frames accepted by the current take.
    bool hasArmedPlan = false;
    bool hasLastFinishedPlan = false;
    bool operator==(const TakeStatus&) const = default;
};

// A destination id is an opaque safe basename, never a path. It must
// be non-empty, bounded, and contain only letters, digits, '-', '_'
// and interior '.' separators. Separators, drive/ADS colons, control
// characters, leading/trailing dots, consecutive dots and other
// punctuation are rejected, as are Windows reserved device names
// (matched case-insensitively on the stem before the first '.').
// This mirrors the safe-basename spirit of the WAV sink without
// opening anything.
inline bool isSafeDestinationId(std::string_view destination, TakeError& error) noexcept {
    if (destination.empty()) {
        error = TakeError::destination_empty;
        return false;
    }
    if (destination.size() > kMaxDestinationLength) {
        error = TakeError::destination_too_long;
        return false;
    }
    if (destination.front() == '.' || destination.back() == '.') {
        error = TakeError::destination_path_like;
        return false;
    }
    for (std::size_t i = 0; i < destination.size(); ++i) {
        const auto c = static_cast<unsigned char>(destination[i]);
        const bool alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9');
        if (!alnum && c != '-' && c != '_' && c != '.') {
            error = TakeError::destination_path_like;
            return false;
        }
        if (c == '.' && i > 0 && destination[i - 1] == '.') {
            error = TakeError::destination_path_like;
            return false;
        }
    }
    const std::size_t stemEnd = destination.find('.');
    const std::string_view stem =
        stemEnd == std::string_view::npos ? destination : destination.substr(0, stemEnd);
    static constexpr std::string_view reserved[] = {
        "CON", "PRN", "AUX", "NUL",
        "CONIN$", "CONOUT$",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    };
    for (const std::string_view name : reserved) {
        if (stem.size() != name.size()) continue;
        bool match = true;
        for (std::size_t i = 0; i < stem.size(); ++i) {
            auto upper = static_cast<unsigned char>(stem[i]);
            if (upper >= 'a' && upper <= 'z') upper = static_cast<unsigned char>(upper - 'a' + 'A');
            if (upper != static_cast<unsigned char>(name[i])) {
                match = false;
                break;
            }
        }
        if (match) {
            error = TakeError::destination_reserved;
            return false;
        }
    }
    return true;
}

class TakeAuthorization {
public:
    TakeAuthorization() : issuerId_(nextIssuerId()) {}
    // Exclusive ownership of one issuer identity. Copying or
    // moving a gate would duplicate issuerId_ (and the live ticket,
    // armed plan and destination history it names), so two
    // supposedly independent gates would issue tickets that are
    // indistinguishable from one another and the issuer uniqueness
    // above would silently fail. No caller copies or moves a gate:
    // the coordinator holds one in place and tests default-construct
    // their own. A replacement gate must be freshly constructed, so
    // it gets a new issuer and starts Stopped with no authorization.
    TakeAuthorization(const TakeAuthorization&) = delete;
    TakeAuthorization& operator=(const TakeAuthorization&) = delete;
    TakeAuthorization(TakeAuthorization&&) = delete;
    TakeAuthorization& operator=(TakeAuthorization&&) = delete;

    TakeState state() const noexcept { return state_; }
    TakeStatus status() const noexcept {
        return TakeStatus{state_, lastError_, issuerId_, lastIssuedGeneration_,
                          nextGeneration_, acceptedFrames_, armedPlan_.has_value(),
                          lastFinishedPlan_.has_value()};
    }
    std::uint64_t issuer() const noexcept { return issuerId_; }
    std::uint64_t generation() const noexcept { return lastIssuedGeneration_; }
    std::uint64_t nextGeneration() const noexcept { return nextGeneration_; }
    std::uint64_t acceptedFrames() const noexcept { return acceptedFrames_; }
    TakeTicket currentTicket() const noexcept { return currentTicket_; }

    // Valid only while Armed.
    std::optional<TakePlan> armedPlan() const { return state_ == TakeState::Armed ? armedPlan_ : std::nullopt; }
    // Valid while Armed or Running.
    std::optional<TakePlan> currentPlan() const {
        return (state_ == TakeState::Armed || state_ == TakeState::Running) ? armedPlan_ : std::nullopt;
    }
    // Non-allocating counterpart of currentPlan(): reads only the
    // generation field of the armed plan while Armed or Running,
    // and never copies a TakePlan (and its destination string).
    // Safe from noexcept / per-block paths where a bad_alloc from
    // a plan copy would terminate.
    std::optional<std::uint64_t> currentPlanGeneration() const noexcept {
        return (state_ == TakeState::Armed || state_ == TakeState::Running) &&
                       armedPlan_.has_value()
                   ? std::optional<std::uint64_t>(armedPlan_->generation)
                   : std::nullopt;
    }
    // Read-only history of the last successfully finished take. A
    // failed take never overwrites it and it is never re-armed.
    std::optional<TakePlan> lastFinishedPlan() const { return lastFinishedPlan_; }
    bool destinationUsed(std::string_view destination) const noexcept {
        for (const std::string& used : destinationHistory()) {
            if (used == destination) return true;
        }
        return false;
    }
    std::size_t usedDestinationCount() const noexcept { return destinationHistoryCount_; }
    // Chronological, oldest first, at most kDestinationHistoryCapacity.
    std::span<const std::string> destinationHistory() const noexcept {
        return std::span<const std::string>(destinationHistory_.data(), destinationHistoryCount_);
    }

    // Stopped -> Armed. Validates source, confirmation, generation,
    // roster and destination before mutating anything. A successful
    // arm allocates expectedGeneration (consuming it permanently),
    // reserves the destination, and stores the reviewed plan.
    TakeResult arm(const ArmRequest& request) {
        if (state_ != TakeState::Stopped) return {false, TakeError::wrong_state};
        if (!isValidSource(request.source) || request.source != TakeSource::LocalForeground)
            return {false, TakeError::wrong_source};
        if (!request.foregroundConfirmed) return {false, TakeError::unconfirmed};
        if (request.expectedGeneration != nextGeneration_)
            return {false, TakeError::wrong_generation};
        if (nextGeneration_ == std::numeric_limits<std::uint64_t>::max())
            return {false, TakeError::generation_exhausted};
        if (request.roster.empty()) return {false, TakeError::roster_empty};
        if (request.roster.size() > kMaxTakeTracks) return {false, TakeError::roster_too_many};
        for (std::size_t i = 0; i < request.roster.size(); ++i) {
            const TakeTrack& track = request.roster[i];
            if (!isValidTrackKind(track.kind)) return {false, TakeError::roster_unknown_kind};
            for (std::size_t j = 0; j < i; ++j) {
                if (request.roster[j].kind == track.kind)
                    return {false, TakeError::roster_duplicate};
            }
            if (!track.reviewed) return {false, TakeError::roster_unreviewed};
        }
        TakeError destinationError = TakeError::none;
        if (!isSafeDestinationId(request.destination, destinationError))
            return {false, destinationError};
        if (destinationUsed(request.destination))
            return {false, TakeError::destination_duplicate};

        // All checks passed: only now mutate.
        TakePlan plan;
        plan.generation = request.expectedGeneration;
        plan.trackCount = request.roster.size();
        for (std::size_t i = 0; i < request.roster.size(); ++i) plan.tracks[i] = request.roster[i];
        plan.destination = request.destination;
        plan.source = request.source;
        plan.foregroundConfirmed = request.foregroundConfirmed;
        armedPlan_ = plan;
        lastIssuedGeneration_ = plan.generation;
        ++nextGeneration_;
        recordDestination(plan.destination);
        lastError_ = TakeError::none;
        state_ = TakeState::Armed;
        return {true, TakeError::none};
    }

    // Armed -> Running, with the generation allocated by arm(). A
    // stale or wrong generation is refused without advancing state
    // or consuming a serial.
    BeginResult begin(std::uint64_t expectedGeneration) {
        if (state_ != TakeState::Armed || !armedPlan_.has_value())
            return {false, TakeError::not_armed, {}};
        if (expectedGeneration != armedPlan_->generation)
            return {false, TakeError::wrong_generation, {}};
        if (issuerId_ == 0 || nextSerial_ == std::numeric_limits<std::uint64_t>::max())
            return {false, TakeError::generation_exhausted, {}};
        ++nextSerial_;
        currentTicket_ = TakeTicket{armedPlan_->generation, nextSerial_, issuerId_};
        acceptedFrames_ = 0;
        lastError_ = TakeError::none;
        state_ = TakeState::Running;
        return {true, TakeError::none, currentTicket_};
    }

    // Running only. A ticket that is not the current (issuer,
    // generation, serial) ticket -- including a foreign gate's
    // ticket with the same generation and serial -- is refused and
    // the frame counter does not move.
    // Zero frames and frames past kMaxTakeFrames are likewise
    // refused without changing state.
    TakeResult accept(TakeTicket ticket, std::uint32_t count) {
        if (!ticket.valid() || ticket != currentTicket_)
            return {false, TakeError::stale_ticket};
        if (state_ != TakeState::Running) return {false, TakeError::wrong_state};
        if (count == 0 || count > kMaxTakeFrames - acceptedFrames_)
            return {false, TakeError::bad_frame_count};
        acceptedFrames_ += count;
        return {true, TakeError::none};
    }

    // Running -> Finished. The plan becomes the read-only
    // last-finished history and the current ticket is invalidated.
    TakeResult finish() {
        if (state_ != TakeState::Running || !armedPlan_.has_value())
            return {false, TakeError::wrong_state};
        lastFinishedPlan_ = armedPlan_;
        armedPlan_.reset();
        currentTicket_ = {};
        state_ = TakeState::Finished;
        return {true, TakeError::none};
    }

    // Armed / Running -> Failed. The current ticket (if any) is
    // invalidated; the last finished plan (if any) is retained
    // untouched.
    TakeResult fail(TakeError reason = TakeError::fault) {
        if (state_ != TakeState::Armed && state_ != TakeState::Running)
            return {false, TakeError::wrong_state};
        lastError_ = reason == TakeError::none ? TakeError::fault : reason;
        armedPlan_.reset();
        currentTicket_ = {};
        state_ = TakeState::Failed;
        return {true, TakeError::none};
    }

    // Armed / Running / Finished / Failed -> Stopped, invalidating
    // the current ticket and generation binding. Stopped is an
    // idempotent no-op. The last finished plan and the destination
    // history survive; issued generations are never reused.
    TakeResult stop() {
        if (state_ == TakeState::Stopped) return {true, TakeError::none};
        armedPlan_.reset();
        currentTicket_ = {};
        acceptedFrames_ = 0;
        lastError_ = TakeError::none;
        state_ = TakeState::Stopped;
        return {true, TakeError::none};
    }

private:
    void recordDestination(const std::string& destination) {
        if (destinationHistoryCount_ < kDestinationHistoryCapacity) {
            destinationHistory_[destinationHistoryCount_++] = destination;
            return;
        }
        // Bounded: evict the oldest entry, keeping chronological order.
        for (std::size_t i = 1; i < kDestinationHistoryCapacity; ++i)
            destinationHistory_[i - 1] = destinationHistory_[i];
        destinationHistory_[kDestinationHistoryCapacity - 1] = destination;
    }

    static std::uint64_t nextIssuerId() noexcept {
        // Process-wide, never reused: the first gate gets 1. The
        // counter stops at numeric_limits::max() without issuing
        // it, so it can never wrap into an id already in use. On
        // exhaustion returns 0 (unissued, never issued to a gate),
        // and begin() refuses for such a gate.
        static std::atomic<std::uint64_t> counter{1};
        std::uint64_t current = counter.load(std::memory_order_relaxed);
        while (current != std::numeric_limits<std::uint64_t>::max()) {
            if (counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
                return current;
            // `current` now holds the freshly observed value; retry.
        }
        return 0;
    }

    std::uint64_t issuerId_ = 0;
    TakeState state_ = TakeState::Stopped;
    TakeError lastError_ = TakeError::none;
    std::uint64_t lastIssuedGeneration_ = 0;
    std::uint64_t nextGeneration_ = 1;
    std::uint64_t nextSerial_ = 0;
    TakeTicket currentTicket_{};
    std::uint64_t acceptedFrames_ = 0;
    std::optional<TakePlan> armedPlan_;
    std::optional<TakePlan> lastFinishedPlan_;
    std::array<std::string, kDestinationHistoryCapacity> destinationHistory_{};
    std::size_t destinationHistoryCount_ = 0;
};

} // namespace fw::take_authorization
