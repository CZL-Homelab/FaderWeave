// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::multitrack_take. No devices,
// permissions, files or audio: compile directly with
//   g++ -std=c++20 -Iapps/native tests/desktop/multitrack_take_tests.cpp apps/native/audio/multitrack.cpp -o multitrack_take_tests
// In-memory sinks only. The coordinator is R&D and unlinked from
// production; these tests exercise its decisions, never a host.
#include "audio/multitrack_take.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

// Synthetic, one-shot allocation failure injection for the muted
// zero-fill path. No production hook is added: the test replaces
// global operator new and throws std::bad_alloc once for a chosen
// allocation size while armed.
namespace {
struct AllocationFailure {
    std::size_t bytes = 0;
    int remaining = 0;
};
AllocationFailure g_allocationFailure;
} // namespace

void* operator new(std::size_t size) {
    if (g_allocationFailure.remaining > 0 && size == g_allocationFailure.bytes) {
        --g_allocationFailure.remaining;
        throw std::bad_alloc();
    }
    if (void* const block = std::malloc(size == 0 ? 1 : size)) return block;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* block) noexcept { std::free(block); }
void operator delete(void* block, std::size_t) noexcept { std::free(block); }
void operator delete[](void* block) noexcept { std::free(block); }
void operator delete[](void* block, std::size_t) noexcept { std::free(block); }

namespace {

class ThrowOnAllocation {
public:
    explicit ThrowOnAllocation(std::size_t bytes) {
        g_allocationFailure = AllocationFailure{bytes, 1};
    }
    ~ThrowOnAllocation() { g_allocationFailure = AllocationFailure{}; }
    ThrowOnAllocation(const ThrowOnAllocation&) = delete;
    ThrowOnAllocation& operator=(const ThrowOnAllocation&) = delete;
};

using namespace fw;
using namespace fw::multitrack_take;
using namespace fw::take_authorization;

// The coordinator owns the gate and the sink registrations: copying
// or moving it would duplicate live ticket state over shared sinks.
static_assert(!std::is_copy_constructible_v<MultiTrackTakeCoordinator>,
              "coordinator must not be copy-constructible");
static_assert(!std::is_copy_assignable_v<MultiTrackTakeCoordinator>,
              "coordinator must not be copy-assignable");
static_assert(!std::is_move_constructible_v<MultiTrackTakeCoordinator>,
              "coordinator must not be move-constructible");
static_assert(!std::is_move_assignable_v<MultiTrackTakeCoordinator>,
              "coordinator must not be move-assignable");

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void checkEq(std::uint64_t got, std::uint64_t want, const char* message) {
    if (got != want) throw std::runtime_error(message);
}

struct AppendRecord {
    std::vector<std::uint8_t> bytes;
    std::uint32_t firstFrame = 0;
};

class RecordingSink final : public MultiTrackSink {
public:
    std::vector<AppendRecord> appends;
    std::vector<std::uint32_t> seals;
    std::size_t failOnCall = 0; // 0 means never fail.
    bool failSeal = false;
    std::size_t calls = 0;

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        ++calls;
        appends.push_back(AppendRecord{std::vector<std::uint8_t>(bytes.begin(), bytes.end()), firstFrame});
        return failOnCall == 0 || calls != failOnCall;
    }
    bool seal(std::uint32_t committed) noexcept override {
        seals.push_back(committed);
        return !failSeal;
    }
};

// Allocation-free sink for fault injection: append/seal only touch
// fixed arrays so the injected allocation failure lands on the core's
// muted zero-fill buffer, never in test bookkeeping.
class FixedSink final : public MultiTrackSink {
public:
    std::array<std::uint32_t, 8> appendFirst{};
    std::array<std::size_t, 8> appendBytes{};
    std::size_t appendCalls = 0;
    std::array<std::uint32_t, 4> seals{};
    std::size_t sealCalls = 0;
    bool failSeal = false;

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        if (appendCalls < appendFirst.size()) {
            appendFirst[appendCalls] = firstFrame;
            appendBytes[appendCalls] = bytes.size();
        }
        ++appendCalls;
        return true;
    }
    bool seal(std::uint32_t committed) noexcept override {
        if (sealCalls < seals.size()) seals[sealCalls] = committed;
        ++sealCalls;
        return !failSeal;
    }
};

std::vector<std::uint8_t> batch(std::uint32_t count, std::size_t bytesPerFrame, std::uint8_t fill) {
    return std::vector<std::uint8_t>(static_cast<std::size_t>(count) * bytesPerFrame, fill);
}
// Per-byte pattern so the two sources are provably distinct at
// every byte, not just by a uniform fill value.
std::vector<std::uint8_t> pattern(std::uint32_t count, std::size_t bytesPerFrame, std::uint8_t seed) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count) * bytesPerFrame);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i & 0xFF));
    return bytes;
}
bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t byte) { return byte == 0; });
}

std::vector<SinkBinding> bindings(std::initializer_list<SinkBinding> list) {
    return std::vector<SinkBinding>(list.begin(), list.end());
}

std::vector<MultiTrackFrame> framesOf(std::initializer_list<const std::vector<std::uint8_t>*> payloads) {
    std::vector<MultiTrackFrame> frames;
    for (const auto* payload : payloads) frames.push_back(MultiTrackFrame{*payload});
    return frames;
}

std::array<TakeTrack, 2> programmeHost() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host)};
}
std::array<TakeTrack, 3> allThree() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host),
            TakeTrack::reviewedTrack(TrackKind::Guest)};
}

void happyPathBindsAuthorizationAndCore() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok,
          "local foreground arm succeeds");
    check(take.status().phase == CoordinatorPhase::armed, "coordinator armed");
    check(take.status().plan.has_value() && take.status().plan->generation == 1,
          "armed plan generation 1");

    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "sink roster binds in plan order");
    const auto [beginResult, ticketOpt] = take.begin(1);
    check(beginResult.ok && ticketOpt.has_value(), "begin issues ticket");
    const TakeTicket ticket = *ticketOpt;
    checkEq(ticket.generation, 1, "ticket binds generation 1");
    check(take.status().phase == CoordinatorPhase::running, "coordinator running");

    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "push first batch");
    const auto p2 = batch(4, 2, 0x11), h2 = batch(4, 2, 0x21);
    check(take.push(ticket, framesOf({&p2, &h2}), 4, 4).ok, "push second batch");
    check(programme.appends.size() == 2 && host.appends.size() == 2, "both sinks saw both batches");
    check(programme.appends[0].bytes == p && host.appends[1].bytes == h2, "each sink saw only its own payload");
    check(programme.appends[0].firstFrame == 0 && host.appends[1].firstFrame == 4,
          "sinks share the common frame order 0, 4");
    checkEq(take.status().acceptedFrames, 8, "gate accepted 8 frames");

    check(take.finish().ok, "finish succeeds");
    const CoordinatorStatus done = take.status();
    check(done.phase == CoordinatorPhase::complete, "complete only after both finish");
    check(done.multi.has_value() && done.multi->phase == MultiTrackPhase::complete &&
              done.multi->committed == 8 && done.multi->recovered, "core committed 8, recovered");
    check(take.authorization().lastFinishedPlan().has_value() &&
              take.authorization().lastFinishedPlan()->destination == "take-1",
          "gate recorded the finished plan");
    check(programme.seals.size() == 1 && programme.seals[0] == 8 && host.seals.size() == 1 &&
              host.seals[0] == 8, "each sink sealed exactly once to 8");
}

void unauthorizedOrUnconfirmedWritesNothing() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::Phone, true, roster, "take-1", 1}).error ==
              TakeError::wrong_source, "phone approval rejected");
    check(take.arm(ArmRequest{TakeSource::LocalForeground, false, roster, "take-1", 1}).error ==
              TakeError::unconfirmed, "unconfirmed rejected");
    check(take.status().phase == CoordinatorPhase::idle, "rejected arms leave idle");
    check(!take.authorization().currentPlan().has_value(), "no plan after rejection");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).error == CoordinatorError::wrong_state,
          "binding before arm refused");
    check(programme.appends.empty() && host.appends.empty() && programme.seals.empty(),
          "no sink touched by rejected approval or early bind");
}

void sinkRosterMustMatchPlanExactly() {
    RecordingSink programme, host, guest, spare;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    // Wrong order, missing track, extra track, wrong kind, null and
    // duplicate sinks all fail closed and leave the gate Armed.
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Host, &host},
                          SinkBinding{TrackKind::Programme, &programme}}), "take-1", 1).error ==
              CoordinatorError::roster_mismatch, "reversed roster refused");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme}}), "take-1", 1).error ==
              CoordinatorError::roster_mismatch, "short roster refused");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host},
                          SinkBinding{TrackKind::Guest, &guest}}), "take-1", 1).error == CoordinatorError::roster_mismatch,
          "extra track refused");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Guest, &guest}}), "take-1", 1).error == CoordinatorError::roster_mismatch,
          "wrong kind refused");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, nullptr},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).error == CoordinatorError::sink_roster,
          "null sink refused");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &programme}}), "take-1", 1).error == CoordinatorError::sink_roster,
          "duplicate sink refused");
    check(take.status().phase == CoordinatorPhase::armed, "failed binds leave gate armed");
    check(!take.status().multi.has_value(), "no frame core created by failed binds");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "correct roster binds after refusals");
    check(spare.appends.empty(), "spare sink never touched");
}

void expiredOrWrongTicketWritesNothing() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    check(take.begin(2).first.error == TakeError::wrong_generation, "begin with wrong generation refused");
    check(take.status().phase == CoordinatorPhase::bound, "wrong generation leaves bound");
    const auto [beginResult, ticketOpt] = take.begin(1);
    check(beginResult.ok && ticketOpt.has_value(), "begin with armed generation succeeds");
    const TakeTicket ticket = *ticketOpt;
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(TakeTicket{ticket.generation, ticket.serial + 1}, framesOf({&p, &h}), 4, 0).error ==
              TakeError::stale_ticket, "wrong serial refused");
    check(take.push(TakeTicket{999, ticket.serial}, framesOf({&p, &h}), 4, 0).error ==
              TakeError::stale_ticket, "wrong generation refused");
    check(take.push(TakeTicket{}, framesOf({&p, &h}), 4, 0).error == TakeError::stale_ticket,
          "empty ticket refused");
    check(programme.appends.empty() && host.appends.empty(), "stale tickets write no sink");
    checkEq(take.status().acceptedFrames, 0, "stale tickets advance no counter");
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "current ticket pushes");
    check(take.finish().ok, "finish");
    check(take.push(ticket, framesOf({&p, &h}), 4, 4).error == TakeError::wrong_state,
          "ticket is dead after finish");
    check(programme.appends.size() == 1, "dead ticket wrote nothing extra");
}

void malformedFramesWriteNothingAndRunSurvives() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto good = batch(4, 2, 0x10), goodH = batch(4, 2, 0x20);
    const auto shortPayload = batch(4, 1, 0x10); // 4 bytes, need 8.
    check(take.push(ticket, framesOf({&good, &goodH}), 0, 0).error == TakeError::bad_frame_count,
          "zero count refused");
    check(take.push(ticket, framesOf({&good, &goodH}), 4, 2).error == TakeError::bad_frame_count,
          "out-of-order firstFrame refused");
    check(take.push(ticket, framesOf({&good}), 4, 0).error == TakeError::bad_frame_count,
          "wrong track count refused");
    check(take.push(ticket, framesOf({&shortPayload, &goodH}), 4, 0).error == TakeError::bad_frame_count,
          "short payload refused");
    check(programme.appends.empty() && host.appends.empty(), "malformed pushes write no sink");
    check(take.status().phase == CoordinatorPhase::running, "run survives malformed pushes");
    check(take.push(ticket, framesOf({&good, &goodH}), 4, 0).ok, "well-formed push still accepted");
    check(take.finish().ok, "finish after malformed pushes");
}

void singleTrackSinkFailureSealsCommonPrefixAndFails() {
    RecordingSink programme, host;
    host.failOnCall = 2; // Second batch fails on the host sink only.
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p1 = batch(4, 2, 0x10), h1 = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p1, &h1}), 4, 0).ok, "first batch accepted");
    const auto p2 = batch(4, 2, 0x11), h2 = batch(4, 2, 0x21);
    check(!take.push(ticket, framesOf({&p2, &h2}), 4, 4).ok, "failing batch refused");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed, "sink failure reports failed");
    check(failed.error == CoordinatorError::sink, "failure detail is sink");
    check(failed.multi.has_value() && failed.multi->phase == MultiTrackPhase::failed &&
              failed.multi->committed == 4, "core sealed to the common prefix of 4");
    check(programme.seals.size() == 1 && programme.seals[0] == 4 && host.seals.size() == 1 &&
              host.seals[0] == 4, "both sinks sealed exactly once to 4");
    check(take.authorization().state() == TakeState::Failed, "gate failed with the core");
    check(!take.authorization().lastFinishedPlan().has_value(), "failed take is not history");
    check(take.finish().error == TakeError::wrong_state, "failed take cannot finish complete");
    check(take.stop().ok, "stop resets a failed take");
    check(take.status().phase == CoordinatorPhase::idle, "idle after stop");
    checkEq(take.status().nextGeneration, 2, "generation consumed by the failed arm is not reused");
}

void mutedTrackWritesZerosAndOthersKeepPayload() {
    RecordingSink programme, host, guest;
    MultiTrackTakeCoordinator take(2);
    const auto roster = allThree();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host},
                          SinkBinding{TrackKind::Guest, &guest}}), "take-1", 1).ok, "bind three");
    const auto ticket = take.begin(1).second.value();
    check(take.setMuted(TrackKind::Host, true), "mute host by kind");
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20), g = batch(4, 2, 0x30);
    check(take.push(ticket, framesOf({&p, &h, &g}), 4, 0).ok, "push with muted host");
    check(programme.appends[0].bytes == p && guest.appends[0].bytes == g,
          "unmuted tracks keep their real payloads");
    check(host.appends[0].bytes.size() == h.size() && allZero(host.appends[0].bytes),
          "muted track receives zero bytes of identical length");
    check(take.finish().ok, "finish with muted track");
    check(take.status().phase == CoordinatorPhase::complete, "mute does not affect completion");
}

void failedSealForbidsCompleteAndCancelSealsOnce() {
    RecordingSink programme, host;
    host.failSeal = true;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "push");
    check(!take.finish().ok, "finish refused when a seal fails");
    check(take.status().phase == CoordinatorPhase::failed, "seal failure reports failed");
    check(take.status().error == CoordinatorError::seal, "finish seal failure reports seal detail");
    check(!take.status().multi->recovered, "recovered is false when a seal fails");
    check(take.stop().ok, "stop after seal failure");

    RecordingSink p2, h2;
    MultiTrackTakeCoordinator take2(2);
    check(take2.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 1}).ok, "arm second");
    check(take2.bindSinks(bindings({SinkBinding{TrackKind::Programme, &p2},
                           SinkBinding{TrackKind::Host, &h2}}), "take-2", 1).ok, "bind second");
    check(take2.begin(1).first.ok, "begin second");
    check(take2.cancel().ok, "cancel succeeds");
    check(take2.status().phase == CoordinatorPhase::cancelled, "cancelled phase");
    check(p2.seals.size() == 1 && h2.seals.size() == 1, "cancel seals each sink exactly once");
    check(take2.cancel().error == TakeError::wrong_state, "second cancel refused");
}

void badBytesPerFrameBindsNothing() {
    RecordingSink programme;
    MultiTrackTakeCoordinator take(0);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &programme}}), "take-1", 1).error ==
              CoordinatorError::frame_range, "bytesPerFrame 0 fails bind before any sink");
    check(programme.appends.empty() && programme.seals.empty(), "nothing written");
}


void runningStopSealsCommonPrefixAndReopens() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "push before stop");
    check(take.stop().ok, "running stop succeeds");
    check(take.status().phase == CoordinatorPhase::idle, "idle after running stop");
    check(take.authorization().state() == TakeState::Stopped, "gate stopped");
    check(programme.seals.size() == 1 && programme.seals[0] == 4 &&
              host.seals.size() == 1 && host.seals[0] == 4,
          "running stop seals each sink exactly once to the common prefix");
    check(take.push(ticket, framesOf({&p, &h}), 4, 4).error == TakeError::wrong_state,
          "ticket is dead after stop");
    // Reopen under the next generation; the old sinks are untouched.
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 2}).ok,
          "re-arm after stop consumes generation 2");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-2", 2).ok, "re-bind");
    check(take.begin(2).first.ok, "re-begin with generation 2");
    check(programme.seals.size() == 1, "reopening does not reseal old sinks");
}

void stopSealFailureStaysFailedThenSecondStopConfirms() {
    RecordingSink programme, host;
    host.failSeal = true;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "push before stop");
    check(!take.stop().ok, "stop with a failing seal reports failure, not success");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed, "seal failure on stop stays failed");
    check(failed.error == CoordinatorError::seal, "failure detail is seal");
    check(failed.multi.has_value() && failed.multi->committed == 4 && !failed.multi->recovered,
          "core retained: committed 4, not recovered");
    check(failed.committedFrames == 4, "committedFrames reports the sealed prefix");
    check(programme.seals.size() == 1 && host.seals.size() == 1, "seal attempted exactly once");
    check(take.stop().ok, "second stop confirms the reset");
    check(take.status().phase == CoordinatorPhase::idle, "idle after confirming stop");
    check(!take.status().multi.has_value(), "core dropped after confirming stop");
    check(programme.seals.size() == 1 && host.seals.size() == 1, "confirming stop does not reseal");
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 2}).ok,
          "reopen after confirmed stop");
}

void stopFromArmedAndBoundWritesNothing() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    check(take.stop().ok, "stop from idle is idempotent");
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.stop().ok, "stop from armed");
    check(programme.appends.empty() && programme.seals.empty(), "armed stop touches no sink");
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 2}).ok, "re-arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-2", 2).ok, "bind");
    check(take.stop().ok, "stop from bound");
    check(programme.appends.empty() && programme.seals.empty() && host.seals.empty(),
          "bound stop seals nothing: the core never ran");
}

void sinkFailureSeparatesGateAcceptedFromCommonPrefix() {
    // Sinks are declared before the coordinator: they must outlive it.
    RecordingSink programme, host, nextProgramme, nextHost;
    host.failOnCall = 2;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p1 = batch(4, 2, 0x10), h1 = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p1, &h1}), 4, 0).ok, "first batch");
    const auto p2 = batch(4, 2, 0x11), h2 = batch(4, 2, 0x21);
    check(!take.push(ticket, framesOf({&p2, &h2}), 4, 4).ok, "second batch fails at the sink");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed, "failed after sink failure");
    // The gate approved the batch, but the common prefix is the
    // first batch only; the two numbers must stay distinct.
    checkEq(failed.acceptedFrames, 8, "gate-accepted counter advanced by the approved batch");
    check(failed.committedFrames == 4, "common prefix is the first batch only");
    check(failed.multi.has_value() && failed.multi->committed == 4, "core committed 4");
    check(take.stop().ok, "stop resets the failed take");
    // Next generation: the old ticket must write nothing.
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 2}).ok, "re-arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &nextProgramme},
                                   SinkBinding{TrackKind::Host, &nextHost}}), "take-2", 2).ok, "re-bind");
    check(take.begin(2).first.ok, "re-begin");
    check(take.push(ticket, framesOf({&p1, &h1}), 4, 0).error == TakeError::stale_ticket,
          "previous generation ticket is stale");
    check(nextProgramme.appends.empty() && nextHost.appends.empty(), "old ticket writes no sink");
}


void wrongOrMissingDestinationRejectedBeforeBinding() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm take-1");
    const auto sinks = bindings({SinkBinding{TrackKind::Programme, &programme},
                                 SinkBinding{TrackKind::Host, &host}});
    // Another take's identifier, an empty identifier and a suffix
    // variant are all refused before any sink is registered.
    check(take.bindSinks(sinks, "take-2", 1).error == CoordinatorError::destination_mismatch,
          "another take's destination refused");
    check(take.bindSinks(sinks, "", 1).error == CoordinatorError::destination_mismatch,
          "missing destination refused");
    check(take.bindSinks(sinks, "take-1x", 1).error == CoordinatorError::destination_mismatch,
          "near-miss destination refused");
    check(take.status().phase == CoordinatorPhase::armed, "failed destination binds leave gate armed");
    check(!take.status().multi.has_value(), "no frame core created by destination mismatches");
    check(programme.appends.empty() && programme.seals.empty() && host.appends.empty(),
          "destination mismatches write no sink");
    check(take.bindSinks(sinks, "take-1", 1).ok, "the plan's own destination binds");
    check(take.status().boundDestination == "take-1", "bound destination reported from the plan");
}

void staleGenerationRejectedBeforeBinding() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm generation 1");
    const auto sinks = bindings({SinkBinding{TrackKind::Programme, &programme},
                                 SinkBinding{TrackKind::Host, &host}});
    check(take.bindSinks(sinks, "take-1", 2).error == CoordinatorError::stale_generation,
          "future generation refused");
    check(take.bindSinks(sinks, "take-1", 0).error == CoordinatorError::stale_generation,
          "zero generation refused");
    check(take.status().phase == CoordinatorPhase::armed, "stale binds leave gate armed");
    check(take.bindSinks(sinks, "take-1", 1).ok, "current generation binds");
    check(take.stop().ok, "stop resets");
    // After a stop, the old generation is stale even with its own
    // destination; the next arm's generation is the only one that binds.
    check(take.bindSinks(sinks, "take-1", 1).error == CoordinatorError::wrong_state,
          "bind after stop refused");
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 2}).ok, "re-arm generation 2");
    check(take.bindSinks(sinks, "take-1", 1).error == CoordinatorError::stale_generation,
          "previous generation refused after re-arm");
    check(take.bindSinks(sinks, "take-2", 1).error == CoordinatorError::stale_generation,
          "destination alone does not rescue a stale generation");
    check(take.bindSinks(sinks, "take-2", 2).ok, "new generation with its destination binds");
}

void destructorSealsRunningTakeExactlyOnce() {
    RecordingSink programme, host;
    const auto roster = programmeHost();
    {
        auto take = std::make_unique<MultiTrackTakeCoordinator>(2);
        check(take->arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
        check(take->bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                        SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
        const auto ticket = take->begin(1).second.value();
        const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
        check(take->push(ticket, framesOf({&p, &h}), 4, 0).ok, "push before destruction");
        // No stop()/cancel()/finish(): destruction itself must seal.
    }
    check(programme.seals.size() == 1 && programme.seals[0] == 4 &&
              host.seals.size() == 1 && host.seals[0] == 4,
          "destructor seals a running take exactly once to 4");
    // After finish or cancel the core has already sealed; destroying
    // the coordinator must not seal a second time.
    {
        auto take = std::make_unique<MultiTrackTakeCoordinator>(2);
        check(take->arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 1}).ok, "arm second");
        check(take->bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                        SinkBinding{TrackKind::Host, &host}}), "take-2", 1).ok, "bind second");
        const auto ticket = take->begin(1).second.value();
        const auto p = batch(2, 2, 0x10), h = batch(2, 2, 0x20);
        check(take->push(ticket, framesOf({&p, &h}), 2, 0).ok, "push second");
        check(take->finish().ok, "finish second");
    }
    check(programme.seals.size() == 2 && programme.seals[1] == 2,
          "finished take sealed once by finish, not again by the destructor");
    // An armed (never begun) coordinator touches no sink on destruction.
    {
        auto take = std::make_unique<MultiTrackTakeCoordinator>(2);
        check(take->arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-3", 1}).ok, "arm third");
    }
    check(programme.seals.size() == 2, "armed destructor touches no sink");
}

void twoDistinguishableSourcesAndFirstBatchSinkFailure() {
    // Two sources with distinct per-byte patterns; the host sink
    // refuses its first append, so the common prefix is zero and
    // the take must be visibly incomplete, never complete.
    RecordingSink programme, host;
    host.failOnCall = 1;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);
    check(p != h, "source patterns are distinct");
    check(!take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "first batch refused by host sink");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed, "first-batch sink failure reports failed");
    check(failed.committedFrames == 0 && failed.multi.has_value() && failed.multi->committed == 0,
          "common prefix is zero when the first batch fails");
    check(programme.seals.size() == 1 && programme.seals[0] == 0 &&
              host.seals.size() == 1 && host.seals[0] == 0,
          "both sinks sealed exactly once to 0");
    check(take.finish().error == TakeError::wrong_state, "failed take cannot finish complete");
}

void twoDistinguishableSourcesKeepPatternsSeparate() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p1 = pattern(4, 2, 0x11), h1 = pattern(4, 2, 0x77);
    const auto p2 = pattern(4, 2, 0x33), h2 = pattern(4, 2, 0x99);
    check(take.push(ticket, framesOf({&p1, &h1}), 4, 0).ok, "push first batch");
    check(take.push(ticket, framesOf({&p2, &h2}), 4, 4).ok, "push second batch");
    check(programme.appends.size() == 2 && host.appends.size() == 2, "two batches per sink");
    check(programme.appends[0].bytes == p1 && programme.appends[1].bytes == p2,
          "programme sink saw only programme patterns");
    check(host.appends[0].bytes == h1 && host.appends[1].bytes == h2,
          "host sink saw only host patterns");
    check(programme.appends[0].bytes != host.appends[0].bytes, "patterns never mixed between sinks");
    check(take.finish().ok, "finish");
    checkEq(take.status().committedFrames, 8, "committed 8");
}

void producerAbortSealsCommonPrefixAndFails() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "push before abort");
    // A stale ticket must not abort: no state change, no seal.
    check(take.abort(TakeTicket{ticket.generation, ticket.serial + 1}, AbortReason::overflow).error ==
              TakeError::stale_ticket, "stale ticket cannot abort");
    check(take.status().phase == CoordinatorPhase::running && programme.seals.empty(),
          "stale abort leaves the run untouched");
    check(!take.abort(ticket, AbortReason::overflow).ok, "current ticket aborts the take");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed, "producer overflow reports failed");
    check(failed.error == CoordinatorError::overflow, "abort reason preserved");
    check(failed.authorizationError == TakeError::fault, "gate failed, not stopped");
    check(failed.multi.has_value() && failed.multi->committed == 4 && failed.multi->recovered,
          "abort seals to the committed prefix of 4");
    check(programme.seals.size() == 1 && programme.seals[0] == 4 && host.seals.size() == 1 &&
              host.seals[0] == 4, "abort seals each sink exactly once to 4");
    check(take.finish().error == TakeError::wrong_state, "aborted take cannot finish complete");
    check(take.abort(ticket, AbortReason::interrupted).error == TakeError::wrong_state,
          "abort from failed is refused");
    check(take.stop().ok, "stop resets an aborted take");
    // A disconnect abort from the next generation behaves the same.
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 2}).ok, "re-arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-2", 2).ok, "re-bind");
    const auto ticket2 = take.begin(2).second.value();
    check(!take.abort(ticket2, AbortReason::interrupted).ok, "disconnect aborts with no frames");
    check(take.status().error == CoordinatorError::interrupted, "disconnect reason preserved");
    check(take.status().committedFrames == 0, "zero frames committed on immediate disconnect");
}

void abortSealFailureStaysFailedThenSecondStopConfirms() {
    RecordingSink programme, host;
    host.failSeal = true;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "push before abort");
    check(!take.abort(ticket, AbortReason::overflow).ok, "abort with a failing seal reports failure");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed && failed.error == CoordinatorError::seal,
          "seal failure on abort stays failed with seal detail");
    check(failed.multi.has_value() && failed.multi->committed == 4 && !failed.multi->recovered,
          "core retained: committed 4, not recovered");
    check(programme.seals.size() == 1 && host.seals.size() == 1, "seal attempted exactly once");
    check(take.stop().ok, "second stop confirms the reset");
    check(take.status().phase == CoordinatorPhase::idle, "idle after confirming stop");
    check(programme.seals.size() == 1 && host.seals.size() == 1, "confirming stop does not reseal");
}

void preBeginAndPreBindPushesWriteNothing() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(TakeTicket{}, framesOf({&p, &h}), 4, 0).error == TakeError::wrong_state,
          "push before arm refused");
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.push(TakeTicket{}, framesOf({&p, &h}), 4, 0).error == TakeError::wrong_state,
          "push before bind refused");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    check(take.push(TakeTicket{}, framesOf({&p, &h}), 4, 0).error == TakeError::wrong_state,
          "push before begin refused");
    check(programme.appends.empty() && host.appends.empty() && programme.seals.empty(),
          "no sink touched before begin");
    const auto ticket = take.begin(1).second.value();
    check(take.setMuted(TrackKind::Host, true), "mute host from the first batch");
    check(take.push(ticket, framesOf({&p, &h}), 4, 0).ok, "push with muted host");
    check(host.appends[0].bytes.size() == h.size() && allZero(host.appends[0].bytes),
          "pre-begin mute applies from the first batch only");
    check(take.finish().ok, "finish");
}

void muteAppliesFromNextBatchOnly() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto ticket = take.begin(1).second.value();
    const auto p1 = batch(4, 2, 0x10), h1 = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p1, &h1}), 4, 0).ok, "first batch unmuted");
    check(host.appends[0].bytes == h1, "host kept real payload before mute");
    check(take.setMuted(TrackKind::Host, true), "mute host mid-run");
    const auto p2 = batch(4, 2, 0x11), h2 = batch(4, 2, 0x21);
    check(take.push(ticket, framesOf({&p2, &h2}), 4, 4).ok, "second batch muted");
    check(programme.appends[1].bytes == p2, "programme unaffected by host mute");
    check(host.appends[1].bytes.size() == h2.size() && allZero(host.appends[1].bytes),
          "muted host receives zeros from the next batch");
    check(take.setMuted(TrackKind::Host, false), "unmute host");
    const auto p3 = batch(4, 2, 0x12), h3 = batch(4, 2, 0x22);
    check(take.push(ticket, framesOf({&p3, &h3}), 4, 8).ok, "third batch unmuted");
    check(host.appends[2].bytes == h3, "host keeps payload again after unmute");
    check(take.finish().ok, "finish");
}

void reopenRejectsOldTicketAndLateFrames() {
    RecordingSink programme, host, nextProgramme, nextHost;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "bind");
    const auto oldTicket = take.begin(1).second.value();
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    check(take.push(oldTicket, framesOf({&p, &h}), 4, 0).ok, "push before stop");
    check(take.stop().ok, "stop seals the first take");
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-2", 2}).ok, "re-arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &nextProgramme},
                                   SinkBinding{TrackKind::Host, &nextHost}}), "take-2", 2).ok, "re-bind");
    const auto newTicket = take.begin(2).second.value();
    // Late frames from the old take: the old ticket is stale, and
    // even the new ticket refuses a stale firstFrame.
    check(take.push(oldTicket, framesOf({&p, &h}), 4, 0).error == TakeError::stale_ticket,
          "old ticket rejected in the new take");
    check(take.push(newTicket, framesOf({&p, &h}), 4, 4).error == TakeError::bad_frame_count,
          "late firstFrame rejected in the new take");
    check(take.push(newTicket, framesOf({&p, &h}), 4, 0).ok, "current ticket at frame 0 accepted");
    check(nextProgramme.appends.size() == 1 && nextHost.appends.size() == 1,
          "only the in-order batch reached the new sinks");
    check(take.finish().ok, "finish new take");
}


void mutedZeroFillAllocationFailureFailsAndSealsCommonPrefix() {
    // Reproduce the coordinator invariant break: the gate accepts a batch,
    // then muted zero-fill allocation throws. The take must fail, seal every
    // sink once to the common prefix, keep gate-accepted > committed, and
    // refuse finish() as complete.
    FixedSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "alloc arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "alloc bind");
    const auto ticket = take.begin(1).second.value();
    const auto p1 = batch(4, 2, 0x10), h1 = batch(4, 2, 0x20);
    check(take.push(ticket, framesOf({&p1, &h1}), 4, 0).ok, "first batch before allocation fault");
    check(take.setMuted(TrackKind::Host, true), "mute host before fault");
    const auto p2 = batch(4, 2, 0x11), h2 = batch(4, 2, 0x21);
    const auto failing = framesOf({&p2, &h2});
    TakeResult result;
    {
        ThrowOnAllocation fault(8); // 4 frames * 2 bytes for zero-fill.
        result = take.push(ticket, failing, 4, 4);
    }
    check(!result.ok && result.error == TakeError::fault, "allocation failure fails push");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed, "allocation failure reports failed");
    check(failed.error == CoordinatorError::sink, "allocation failure detail is sink");
    check(failed.authorizationError == TakeError::fault, "gate failed with the take");
    checkEq(failed.acceptedFrames, 8, "gate accepted the failed batch before the fault");
    check(failed.committedFrames == 4, "common prefix is the committed first batch");
    check(failed.multi.has_value() && failed.multi->phase == MultiTrackPhase::failed &&
              failed.multi->accepted == 4 && failed.multi->committed == 4 && failed.multi->recovered,
          "core failed and sealed to the common prefix");
    check(programme.sealCalls == 1 && programme.seals[0] == 4 &&
              host.sealCalls == 1 && host.seals[0] == 4,
          "both sinks sealed exactly once to the common prefix 4");
    check(take.authorization().state() == TakeState::Failed, "gate is failed, not finished");
    check(!take.authorization().lastFinishedPlan().has_value(), "failed take is not history");
    check(take.finish().error == TakeError::wrong_state, "authorized > committed cannot finish complete");
    check(take.stop().ok, "stop resets after allocation failure");
}

void mutedFirstZeroFillAllocationFailureCannotFalseComplete() {
    // The muted track is first and no sink has been appended in the failing
    // batch: without the fix the core's written == accepted still held and
    // finish() could complete while gate-accepted > committed.
    FixedSink programme, host;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "first arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "first bind");
    const auto ticket = take.begin(1).second.value();
    check(take.setMuted(TrackKind::Programme, true), "mute first track");
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    const auto failing = framesOf({&p, &h});
    TakeResult result;
    {
        ThrowOnAllocation fault(8); // First allocation is the muted zero-fill.
        result = take.push(ticket, failing, 4, 0);
    }
    check(!result.ok && result.error == TakeError::fault, "first-track allocation failure fails push");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed && failed.error == CoordinatorError::sink,
          "first-track allocation failure reports sink failed");
    checkEq(failed.acceptedFrames, 4, "gate accepted 4 frames");
    check(failed.committedFrames == 0, "core common prefix is zero");
    check(programme.sealCalls == 1 && programme.seals[0] == 0 &&
              host.sealCalls == 1 && host.seals[0] == 0,
          "both sinks sealed once to the zero common prefix");
    check(take.finish().error == TakeError::wrong_state, "false completion refused");
    check(take.authorization().state() == TakeState::Failed, "gate failed, not finished");
    check(!take.authorization().lastFinishedPlan().has_value(), "no finished history recorded");
    check(take.stop().ok, "stop resets after first-track fault");
}

void allocationFailureWithFailingSealStaysFailed() {
    FixedSink programme, host;
    host.failSeal = true;
    MultiTrackTakeCoordinator take(2);
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "take-1", 1}).ok, "seal arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}), "take-1", 1).ok, "seal bind");
    const auto ticket = take.begin(1).second.value();
    check(take.setMuted(TrackKind::Host, true), "mute host for allocation fault");
    const auto p = batch(4, 2, 0x10), h = batch(4, 2, 0x20);
    const auto failing = framesOf({&p, &h});
    TakeResult result;
    {
        ThrowOnAllocation fault(8);
        result = take.push(ticket, failing, 4, 0);
    }
    check(!result.ok && result.error == TakeError::fault, "allocation failure with seal failure refused");
    const CoordinatorStatus failed = take.status();
    check(failed.phase == CoordinatorPhase::failed, "failed despite seal failure");
    check(failed.error == CoordinatorError::seal, "seal failure detail preserved");
    check(failed.multi.has_value() && failed.multi->committed == 0 && !failed.multi->recovered,
          "core retains unrecovered zero prefix");
    check(take.finish().error == TakeError::wrong_state, "seal-failed take cannot finish");
    check(take.stop().ok, "stop confirms reset");
}

} // namespace

int main() {
    try {
        happyPathBindsAuthorizationAndCore();
        unauthorizedOrUnconfirmedWritesNothing();
        sinkRosterMustMatchPlanExactly();
        expiredOrWrongTicketWritesNothing();
        malformedFramesWriteNothingAndRunSurvives();
        singleTrackSinkFailureSealsCommonPrefixAndFails();
        mutedTrackWritesZerosAndOthersKeepPayload();
        failedSealForbidsCompleteAndCancelSealsOnce();
        badBytesPerFrameBindsNothing();
        runningStopSealsCommonPrefixAndReopens();
        stopSealFailureStaysFailedThenSecondStopConfirms();
        stopFromArmedAndBoundWritesNothing();
        sinkFailureSeparatesGateAcceptedFromCommonPrefix();
        wrongOrMissingDestinationRejectedBeforeBinding();
        staleGenerationRejectedBeforeBinding();
        twoDistinguishableSourcesAndFirstBatchSinkFailure();
        twoDistinguishableSourcesKeepPatternsSeparate();
        producerAbortSealsCommonPrefixAndFails();
        abortSealFailureStaysFailedThenSecondStopConfirms();
        preBeginAndPreBindPushesWriteNothing();
        muteAppliesFromNextBatchOnly();
        reopenRejectsOldTicketAndLateFrames();
        mutedZeroFillAllocationFailureFailsAndSealsCommonPrefix();
        mutedFirstZeroFillAllocationFailureCannotFalseComplete();
        allocationFailureWithFailingSealStaysFailed();
        destructorSealsRunningTakeExactlyOnce();
        std::cout << "multitrack_take: authorization + common frame order + seal-prefix ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
