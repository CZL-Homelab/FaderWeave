// SPDX-License-Identifier: AGPL-3.0-only
// Device-free freshness checks for fw::take_freshness. The Session
// is a real synthetic probe (no backend, no devices, no files) and
// the sinks are in-memory; the bridge under test is the header-only,
// host-unlinked FreshTakeGate. Compile through CTest
// (fw_take_plan_freshness_tests), which links fw_session and
// audio/multitrack.cpp only.
#include "audio/take_plan_freshness.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;
using namespace fw;
using namespace fw::multitrack_take;
using namespace fw::take_authorization;
using namespace fw::take_freshness;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Matrix baseMatrix() {
    Matrix matrix;
    matrix.inputs = 2;
    matrix.outputs = 2;
    matrix.sends[0][0] = {1, 1};
    matrix.sends[1][1] = {1, 1};
    return matrix;
}
Matrix mutedMatrix() {
    Matrix matrix = baseMatrix();
    matrix.sends[0][0] = {};
    return matrix;
}

void untilApplied(Session& session, std::uint64_t serial, const char* what) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        const Status status = session.poll();
        if (status.phase == Phase::running && status.runEpoch != 0 &&
            status.planAccepted == serial && status.planApplied == serial)
            return;
        if (status.phase == Phase::failed) throw std::runtime_error("Probe failed");
        std::this_thread::sleep_for(5ms);
    }
    throw std::runtime_error(what);
}
void untilStopped(Session& session) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (session.poll().phase == Phase::stopped) return;
        std::this_thread::sleep_for(5ms);
    }
    throw std::runtime_error("Probe did not stop");
}

class MemorySink final : public MultiTrackSink {
public:
    std::vector<std::vector<std::uint8_t>> appends;
    std::vector<std::uint32_t> seals;
    bool append(std::span<const std::uint8_t> bytes, std::uint32_t /*firstFrame*/) noexcept override {
        appends.emplace_back(bytes.begin(), bytes.end());
        return true;
    }
    bool seal(std::uint32_t committed) noexcept override {
        seals.push_back(committed);
        return true;
    }
};

std::vector<SinkBinding> programmeHost(MemorySink& programme, MemorySink& host) {
    return {SinkBinding{TrackKind::Programme, &programme}, SinkBinding{TrackKind::Host, &host}};
}
std::array<TakeTrack, 2> roster() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host)};
}
PlanIdentity identity(unsigned run = 1, unsigned revision = 1, unsigned binding = 7,
                      std::uint64_t query = 1) {
    return PlanIdentity{run, revision, binding, query};
}
std::vector<std::uint8_t> batch(std::uint8_t fill) {
    return std::vector<std::uint8_t>(4 * 2, fill); // 4 frames, bytesPerFrame 2.
}
std::vector<MultiTrackFrame> framesOf(const std::vector<std::uint8_t>& a,
                                      const std::vector<std::uint8_t>& b) {
    return {MultiTrackFrame{a}, MultiTrackFrame{b}};
}

void captureBeforeStartReturnsNullopt() {
    Session session;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    check(!gate.capture(identity(), TakeSource::LocalForeground, true).has_value(),
          "capture before any run must be nullopt");
    check(!gate.capture(PlanIdentity{0, 1, 7, 1}, TakeSource::LocalForeground, true).has_value(),
          "capture with unknown run must be nullopt");
    check(!gate.capture(PlanIdentity{1, 1, 7, 0}, TakeSource::LocalForeground, true).has_value(),
          "capture with unknown query must be nullopt");
    check(take.status().phase == CoordinatorPhase::idle, "failed captures leave coordinator idle");
}

void happyPathFreshApprovalRunsAndSeals() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MemorySink programme, host;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);

    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "fresh applied plan must capture");
    check(captured->issued() && session.poll().runEpoch != 0 && session.poll().planApplied == 1,
          "capture is issued under a live epoch at serial 1");
    const auto armed = gate.armFresh(*captured, identity(),
                                     ArmRequest{TakeSource::LocalForeground, true, roster(),
                                                "fresh-1", 1});
    check(armed.ok && armed.freshness == FreshnessError::none, "fresh arm reaches the gate");
    check(gate.hasFreshApproval() && take.status().phase == CoordinatorPhase::armed, "armed with approval");
    check(gate.bindFresh(programmeHost(programme, host), "fresh-1", 1, identity()).ok, "fresh bind");
    const auto begun = gate.beginFresh(1, identity());
    check(begun.ok && begun.ticket.has_value(), "fresh begin issues a ticket");
    check(gate.coordinator().push(*begun.ticket, framesOf(batch(0x10), batch(0x20)), 4, 0).ok,
          "push under fresh ticket");
    check(gate.finish().ok, "finish");
    check(take.status().phase == CoordinatorPhase::complete, "take complete");
    check(programme.seals.size() == 1 && programme.seals[0] == 4 &&
              host.seals.size() == 1 && host.seals[0] == 4,
          "each sink sealed exactly once to 4");
    check(!gate.hasFreshApproval(), "finish drops the fresh approval");
    session.stop();
    untilStopped(session);
}

void nonForegroundAndUnconfirmedNeverReachGate() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MemorySink programme, host;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);

    for (TakeSource bad : {TakeSource::Scene, TakeSource::Phone, TakeSource::Macro,
                           TakeSource::Reconnect, static_cast<TakeSource>(99)}) {
        auto captured = gate.capture(identity(), bad, true);
        check(captured.has_value(), "capture records the presented source");
        const auto armed = gate.armFresh(
            *captured, identity(),
            ArmRequest{bad, true, roster(), "fresh-bad", take.authorization().nextGeneration()});
        check(!armed.ok && armed.freshness == FreshnessError::none &&
                  armed.authorization == TakeError::wrong_source,
              "non-foreground source rejected by the original gate");
        check(take.status().phase == CoordinatorPhase::idle &&
                  take.authorization().nextGeneration() == 1,
              "rejected source consumes no generation");
    }
    auto unconfirmed = gate.capture(identity(), TakeSource::LocalForeground, false);
    check(unconfirmed.has_value(), "capture records unconfirmed approval");
    const auto refused = gate.armFresh(
        *unconfirmed, identity(),
        ArmRequest{TakeSource::LocalForeground, false, roster(), "fresh-bad", 1});
    check(!refused.ok && refused.authorization == TakeError::unconfirmed, "unconfirmed rejected");
    check(take.authorization().nextGeneration() == 1, "unconfirmed consumes no generation");
    // A request that no longer matches the captured approval poisons
    // the capture instead of reaching the gate with a different source.
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    const auto mismatched = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::Phone, true, roster(), "fresh-bad", 1});
    check(!mismatched.ok && mismatched.freshness == FreshnessError::approval_mismatch &&
              mismatched.authorization == TakeError::none,
          "request/source mismatch poisons without reaching the gate");
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-bad", 1})
                  .freshness == FreshnessError::poisoned,
          "mismatched capture is poisoned in the gate registry");
    // The coordinator is still usable by a fresh foreground approval.
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-ok", 1}).ok,
          "fresh foreground arm still succeeds");
    check(programme.appends.empty() && host.appends.empty() && programme.seals.empty(),
          "rejected approvals touched no sink");
    check(gate.stop().ok, "stop armed take");
    session.stop();
    untilStopped(session);
}

void gateRejectionDoesNotBurnCapture() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    const auto wrong = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-gen", 99});
    check(!wrong.ok && wrong.authorization == TakeError::wrong_generation &&
              wrong.freshness == FreshnessError::none,
          "wrong generation is a gate rejection");
    check(captured->issued(), "gate rejection leaves the handle issued for retry");
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-gen", 1}).ok,
          "corrected generation arms with the same capture");
    const auto replay = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-gen", 1});
    check(!replay.ok && replay.freshness == FreshnessError::consumed, "capture is single-use");
    check(take.status().phase == CoordinatorPhase::armed, "replay does not re-arm");
    check(gate.stop().ok, "stop armed take");
    session.stop();
    untilStopped(session);
}

void supersededSerialPoisonsCapture() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MemorySink programme, host;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(session.apply(mutedMatrix()) == 2, "second plan issued serial 2");
    untilApplied(session, 2, "second plan not applied");
    const auto stale = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-stale", 1});
    check(!stale.ok && stale.freshness == FreshnessError::serial_mismatch, "superseded serial rejected");
    const auto replay = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-stale", 1});
    check(!replay.ok && replay.freshness == FreshnessError::poisoned, "poisoned capture stays dead");
    check(take.status().phase == CoordinatorPhase::idle &&
              take.authorization().nextGeneration() == 1,
          "stale approval consumed nothing");
    check(programme.appends.empty() && programme.seals.empty(), "stale approval touched no sink");
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(fresh.has_value() && fresh->issued() && session.poll().planApplied == 2,
          "new capture is issued at serial 2");
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-2", 1}).ok,
          "fresh capture arms after supersede");
    check(gate.stop().ok, "stop armed take");
    session.stop();
    untilStopped(session);
}

void terminationPoisonsAndRestartCannotRevive() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "capture before stop");
    session.stop();
    untilStopped(session);
    const auto afterStop = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-stop", 1});
    check(!afterStop.ok && afterStop.freshness == FreshnessError::not_running,
          "stopped run rejects the old approval");
    check(!gate.capture(identity(), TakeSource::LocalForeground, true).has_value(),
          "capture while stopped is nullopt");
    // Restart re-issues serial 1; the poisoned capture must not revive.
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "restarted plan not applied");
    const auto revived = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-stop", 1});
    check(!revived.ok && revived.freshness == FreshnessError::poisoned,
          "restarted serial 1 does not revive a poisoned capture");
    check(take.status().phase == CoordinatorPhase::idle, "revival attempt armed nothing");
    session.stop();
    untilStopped(session);
}

void identityAndQueryChangesBlockBindAndBegin() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MemorySink programme, host;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    // Each arm consumes a generation and reserves its destination,
    // so successive arms in this scenario use the live next
    // generation and a fresh destination id.
    const auto armOk = [&](const char* destination) {
        auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
        check(captured.has_value(), "capture for bind/begin scenario");
        check(gate.armFresh(*captured, identity(),
                            ArmRequest{TakeSource::LocalForeground, true, roster(), destination,
                                       take.authorization().nextGeneration()})
                  .ok,
              "arm for bind/begin scenario");
    };

    // Serial moves between arm and bind: bind must not touch sinks.
    armOk("fresh-bind-1");
    check(session.apply(mutedMatrix()) == 2, "plan moves between arm and bind");
    untilApplied(session, 2, "moved plan not applied");
    const auto staleBind = gate.bindFresh(programmeHost(programme, host), "fresh-bind-1", take.authorization().generation(), identity());
    check(!staleBind.ok && staleBind.freshness == FreshnessError::serial_mismatch, "stale bind rejected");
    check(programme.appends.empty() && host.appends.empty() && programme.seals.empty(),
          "stale bind touched no sink");
    check(take.status().phase == CoordinatorPhase::armed, "stale bind leaves gate armed");
    check(!gate.hasFreshApproval(), "stale bind expires the fresh approval");
    check(gate.stop().ok, "stop after stale bind");
    check(gate.bindFresh(programmeHost(programme, host), "fresh-bind-1", take.authorization().generation(), identity()).freshness ==
              FreshnessError::no_capture,
          "bind without fresh approval rejected");

    // Binding changes between arm and bind.
    armOk("fresh-bind-2");
    const auto wrongBinding = gate.bindFresh(programmeHost(programme, host), "fresh-bind-2", take.authorization().generation(),
                                             identity(1, 1, 8, 1));
    check(!wrongBinding.ok && wrongBinding.freshness == FreshnessError::identity_mismatch,
          "changed binding blocks bind");
    check(programme.appends.empty(), "changed binding touched no sink");
    check(gate.stop().ok, "stop after binding change");

    // Query changes between arm and bind.
    armOk("fresh-bind-3");
    const auto wrongQuery = gate.bindFresh(programmeHost(programme, host), "fresh-bind-3", take.authorization().generation(),
                                           identity(1, 1, 7, 2));
    check(!wrongQuery.ok && wrongQuery.freshness == FreshnessError::query_mismatch,
          "changed query blocks bind");
    check(gate.stop().ok, "stop after query change");

    // Revision changes between bind and begin.
    armOk("fresh-bind-4");
    check(gate.bindFresh(programmeHost(programme, host), "fresh-bind-4", take.authorization().generation(), identity()).ok, "bind");
    const auto wrongRevision = gate.beginFresh(take.authorization().generation(), identity(1, 2, 7, 1));
    check(!wrongRevision.ok && wrongRevision.freshness == FreshnessError::identity_mismatch &&
              !wrongRevision.ticket.has_value(),
          "changed revision blocks begin");
    check(take.status().phase == CoordinatorPhase::bound, "blocked begin leaves take bound");
    check(programme.appends.empty() && programme.seals.empty(), "blocked begin touched no sink");
    check(gate.stop().ok, "stop after revision change");

    // Query 0 at bind is unknown, not merely different.
    armOk("fresh-bind-5");
    const auto unknownQuery = gate.bindFresh(programmeHost(programme, host), "fresh-bind-5", take.authorization().generation(),
                                             identity(1, 1, 7, 0));
    check(!unknownQuery.ok && unknownQuery.freshness == FreshnessError::query_unknown,
          "unknown query blocks bind");
    check(gate.stop().ok, "stop after unknown query");
    session.stop();
    untilStopped(session);
}

// The cross-run counterexample: a stop and restart that complete
// entirely between two gate polls. The test itself stops the old
// run and polls the terminal status (joining and releasing the
// worker), but the gate never polls the termination. The new run
// re-issues plan serial 1 under the same caller identity, yet its
// native epoch differs, so the old capture cannot arm, an armed
// approval cannot bind, and a bound approval cannot begin. No
// generation is consumed and no sink is touched; a fresh capture
// against the new epoch arms normally.
void unobservedRestartReissuesSerial1WithNewEpoch() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MemorySink programme, host;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    check(&gate.session() == &session, "gate is bound to the real Session by reference");

    // Capture, then stop + poll the terminal status without the
    // gate ever seeing it, and restart into the same serial 1.
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "capture before unobserved stop");
    const std::uint64_t oldEpoch = session.poll().runEpoch;
    check(captured->issued() && oldEpoch != 0, "capture issued under the old epoch");
    const std::uint64_t generationBefore = take.authorization().nextGeneration();
    session.stop();
    untilStopped(session);
    check(session.poll().runEpoch == 0, "terminal status reports no live epoch");
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "restarted plan not applied");
    const std::uint64_t newEpoch = session.poll().runEpoch;
    check(newEpoch != 0 && newEpoch != oldEpoch, "restart changed the native epoch");
    const auto stale = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-restart", generationBefore});
    check(!stale.ok && stale.freshness == FreshnessError::epoch_mismatch,
          "unobserved restart rejects the old capture on epoch, not serial");
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-restart",
                                   generationBefore})
                  .freshness == FreshnessError::poisoned,
          "unobserved restart poisons the old capture in the gate registry");
    check(take.status().phase == CoordinatorPhase::idle &&
              take.authorization().nextGeneration() == generationBefore,
          "epoch rejection consumed no generation");
    check(programme.appends.empty() && host.appends.empty() && programme.seals.empty(),
          "epoch rejection touched no sink");

    // A fresh capture against the new epoch arms with the same
    // caller identity: the epoch, not the identity, told them apart.
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(fresh.has_value() && fresh->issued() && session.poll().runEpoch == newEpoch &&
              session.poll().planApplied == 1,
          "fresh capture is issued under the new epoch at serial 1");
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-restart-2",
                                   take.authorization().nextGeneration()})
              .ok,
          "fresh capture arms after the unobserved restart");
    check(gate.stop().ok, "stop armed take after fresh arm");

    // Arm, then an unobserved restart between arm and bind.
    auto armed = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*armed, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(),
                                   "fresh-restart-bind", take.authorization().nextGeneration()})
              .ok,
          "arm before unobserved restart (bind scenario)");
    session.stop();
    untilStopped(session);
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "restarted plan not applied (bind scenario)");
    const auto staleBind = gate.bindFresh(programmeHost(programme, host), "fresh-restart-bind",
                                          take.authorization().generation(), identity());
    check(!staleBind.ok && staleBind.freshness == FreshnessError::epoch_mismatch,
          "unobserved restart between arm and bind rejects on epoch");
    check(programme.appends.empty() && host.appends.empty() && programme.seals.empty(),
          "epoch-rejected bind touched no sink");
    check(take.status().phase == CoordinatorPhase::armed && !gate.hasFreshApproval(),
          "epoch-rejected bind leaves the take armed without fresh approval");
    check(gate.beginFresh(take.authorization().generation(), identity()).freshness ==
              FreshnessError::no_capture,
          "expired approval cannot begin after epoch-rejected bind");
    check(gate.stop().ok, "stop armed take after epoch-rejected bind");

    // Arm and bind, then an unobserved restart between bind and begin.
    auto bound = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*bound, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(),
                                   "fresh-restart-begin", take.authorization().nextGeneration()})
              .ok,
          "arm before unobserved restart (begin scenario)");
    check(gate.bindFresh(programmeHost(programme, host), "fresh-restart-begin",
                         take.authorization().generation(), identity())
              .ok,
          "bind before unobserved restart (begin scenario)");
    session.stop();
    untilStopped(session);
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "restarted plan not applied (begin scenario)");
    const auto staleBegin = gate.beginFresh(take.authorization().generation(), identity());
    check(!staleBegin.ok && staleBegin.freshness == FreshnessError::epoch_mismatch &&
              !staleBegin.ticket.has_value(),
          "unobserved restart between bind and begin rejects on epoch");
    check(take.status().phase == CoordinatorPhase::bound && !gate.hasFreshApproval(),
          "epoch-rejected begin leaves the take bound without fresh approval");
    check(programme.appends.empty() && programme.seals.empty(),
          "epoch-rejected begin touched no sink");
    check(gate.stop().ok, "stop bound take after epoch-rejected begin");
    session.stop();
    untilStopped(session);
}

void wrongIssuerCannotUseAnotherGatesCapture() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator first(2), second(2);
    FreshTakeGate gateFirst(first, session);
    FreshTakeGate gateSecond(second, session);
    auto captured = gateFirst.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "capture by first gate");
    const auto foreign = gateSecond.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-foreign", 1});
    check(!foreign.ok && foreign.freshness == FreshnessError::wrong_issuer,
          "foreign issuer rejected");
    check(second.status().phase == CoordinatorPhase::idle, "foreign arm touched no coordinator");
    check(gateFirst.armFresh(*captured, identity(),
                             ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-own", 1}).ok,
          "owner gate can still arm its own capture after a foreign attempt");
    check(gateFirst.stop().ok, "stop after foreign-issuer check");
    session.stop();
    untilStopped(session);
}

// The handle is opaque and move-only at the API level: no copy,
// no default construction, no public approval fields to edit.
// A moved-from handle fails closed without poisoning the entry,
// so the moved-to handle still arms exactly once.
void movedFromHandleFailsClosedAndMovedHandleArmsOnce() {
    static_assert(!std::is_copy_constructible_v<FreshCapture>);
    static_assert(!std::is_copy_assignable_v<FreshCapture>);
    static_assert(!std::is_default_constructible_v<FreshCapture>);
    static_assert(std::is_move_constructible_v<FreshCapture>);
    static_assert(std::is_move_assignable_v<FreshCapture>);
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value() && captured->issued(), "capture issued");
    FreshCapture moved = std::move(*captured);
    check(!captured->issued() && moved.issued(), "move zeroes the source handle");
    const auto fromMovedFrom = gate.armFresh(*captured, identity(),
                                             ArmRequest{TakeSource::LocalForeground, true, roster(),
                                                        "fresh-moved-from", 1});
    check(!fromMovedFrom.ok && fromMovedFrom.freshness == FreshnessError::unknown_capture,
          "moved-from handle fails closed");
    check(take.status().phase == CoordinatorPhase::idle, "moved-from attempt armed nothing");
    FreshCapture second = std::move(moved);
    check(!moved.issued() && second.issued(), "second move zeroes its source");
    FreshCapture assigned = std::move(second);
    check(!second.issued() && assigned.issued(), "move construction zeroes its source");
    FreshCapture reassigned = std::move(assigned);
    assigned = std::move(reassigned);
    check(!reassigned.issued() && assigned.issued(), "move assignment zeroes its source");
    check(gate.armFresh(assigned, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-moved", 1}).ok,
          "moved-to handle arms");
    check(gate.stop().ok, "stop moved-handle take");
    session.stop();
    untilStopped(session);
}

// No field on a capture can be edited into validity: a capture
// recorded for Phone / unconfirmed can only be armed by a request
// matching that recorded approval, which the original gate then
// rejects. Presenting a foreground request is an approval
// mismatch that poisons the registry entry.
void recordedApprovalCannotBeEditedIntoForeground() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::Phone, false);
    check(captured.has_value(), "capture records the presented source");
    const auto edited = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-edited", 1});
    check(!edited.ok && edited.freshness == FreshnessError::approval_mismatch &&
              edited.authorization == TakeError::none,
          "foreground request against a Phone capture is an approval mismatch");
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::Phone, false, roster(), "fresh-edited", 1})
                  .freshness == FreshnessError::poisoned,
          "approval mismatch poisons the registry entry");
    check(take.status().phase == CoordinatorPhase::idle &&
              take.authorization().nextGeneration() == 1,
          "edited approval consumed nothing");
    session.stop();
    untilStopped(session);
}

// A consumed capture cannot re-arm even when the coordinator is
// stopped again and the same Session still polls the same epoch
// and serial with a fresh generation available. This is the
// copy-replay scenario with the copy removed: the gate registry,
// not the handle, decides single use.
void consumedCaptureCannotRearmAfterStop() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-once-1", 1}).ok,
          "first arm succeeds");
    check(gate.stop().ok, "stop armed take");
    const auto replay = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-once-2", 2});
    check(!replay.ok && replay.freshness == FreshnessError::consumed,
          "consumed capture cannot re-arm after stop with a new generation");
    check(take.status().phase == CoordinatorPhase::idle &&
              take.authorization().nextGeneration() == 2,
          "replay consumed no generation");
    session.stop();
    untilStopped(session);
}

// A changed query at arm poisons the capture and consumes
// nothing; the next capture can arm normally.
void queryChangeAtArmPoisonsCapture() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    const auto wrongQuery = gate.armFresh(
        *captured, identity(1, 1, 7, 2),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-query", 1});
    check(!wrongQuery.ok && wrongQuery.freshness == FreshnessError::query_mismatch,
          "changed query at arm rejected");
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-query", 1})
                  .freshness == FreshnessError::poisoned,
          "query mismatch poisons the capture");
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-query-2", 1}).ok,
          "fresh capture arms after query poison");
    check(gate.stop().ok, "stop after query scenario");
    session.stop();
    untilStopped(session);
}

// The registry is bounded and single-live: repeated successful
// captures supersede (then reclaim) earlier entries instead of
// filling the registry with live captures, and tokens are never
// reused, so a reclaimed handle fails closed as unknown while a
// merely superseded handle reports superseded.
void captureRegistryIsSingleLiveAndReclaimsDeadSlots() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    std::vector<FreshCapture> handles;
    handles.reserve(kMaxIssuedCaptures + 8);
    for (std::size_t i = 0; i < kMaxIssuedCaptures + 8; ++i) {
        auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
        check(captured.has_value(), "capture beyond the old live capacity still succeeds");
        handles.push_back(std::move(*captured));
        check(handles.back().issued(), "registry capture issued");
    }
    check(gate.hasLiveCapture(), "exactly the newest capture is live");
    check(gate.armFresh(handles.front(), identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-reclaimed", 1})
                  .freshness == FreshnessError::unknown_capture,
          "first handle's slot was reclaimed by a later capture");
    check(gate.armFresh(handles[kMaxIssuedCaptures / 2], identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-superseded", 1})
                  .freshness == FreshnessError::superseded,
          "retained superseded handle reports superseded");
    check(gate.armFresh(handles.back(), identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-newest", 1}).ok,
          "newest capture arms");
    check(!gate.hasLiveCapture(), "arming leaves no live capture");
    check(gate.stop().ok, "stop single-live registry scenario");
    session.stop();
    untilStopped(session);
}


// A second valid capture supersedes the first unused review:
// the first unused review, so the stale handle can still arm.
void newCaptureSupersedesUnusedCapture() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto first = gate.capture(identity(), TakeSource::LocalForeground, true);
    auto second = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(first.has_value() && second.has_value(), "both captures issued");
    const auto stale = gate.armFresh(
        *first, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-superseded", 1});
    check(!stale.ok && stale.freshness == FreshnessError::superseded,
          "older unused capture is superseded by the newer review");
    check(take.authorization().nextGeneration() == 1, "superseded attempt consumed no generation");
    check(gate.armFresh(*second, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-current", 1}).ok,
          "current capture arms after superseding the older one");
    check(gate.stop().ok, "stop supersede scenario");
    session.stop();
    untilStopped(session);
}

// gate.stop() revokes an unused capture even though the
// Session still polls the same epoch and serial.
void gateStopRevokesUnusedCaptureSameEpochSerial() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "capture before gate stop");
    check(gate.stop().ok, "gate stop from idle");
    check(session.poll().phase == Phase::running && session.poll().planApplied == 1,
          "Session epoch and serial are unchanged by gate stop");
    const auto replay = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-after-stop", 1});
    check(!replay.ok && replay.freshness == FreshnessError::revoked,
          "capture revoked by gate stop must not arm under same epoch/serial");
    check(take.status().phase == CoordinatorPhase::idle &&
              take.authorization().nextGeneration() == 1,
          "revoked capture consumed nothing");
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-after-stop-2", 1}).ok,
          "new capture arms after gate stop");
    check(gate.stop().ok, "stop after gate-stop scenario");
    session.stop();
    untilStopped(session);
}

// gate.cancel() from idle revokes an unused capture even
// though the coordinator reports wrong_state.
void gateCancelRevokesUnusedCaptureSameEpochSerial() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "capture before gate cancel");
    gate.cancel(); // Coordinator is idle: wrong_state, but the review is over.
    const auto replay = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-after-cancel", 1});
    check(!replay.ok && replay.freshness == FreshnessError::revoked,
          "capture revoked by gate cancel must not arm");
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-after-cancel-2", 1}).ok,
          "new capture arms after gate cancel");
    check(gate.stop().ok, "stop after gate-cancel scenario");
    session.stop();
    untilStopped(session);
}

// 32+ open/close cycles with dropped handles do not fill
// the registry with live entries: each new capture supersedes
// the previous one and dead slots are reclaimed.
void repeatedCapturesDoNotExhaustRegistry() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    std::optional<FreshCapture> kept;
    for (std::size_t i = 0; i < kMaxIssuedCaptures + 8; ++i) {
        auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
        check(captured.has_value(), "repeated capture must not exhaust the registry");
        if (i == 0) kept = std::move(*captured);
        // All other handles are dropped without ever arming.
    }
    check(kept.has_value(), "first capture retained for the supersede check");
    const auto stale = gate.armFresh(
        *kept, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-repeated-first", 1});
    check(!stale.ok && stale.freshness == FreshnessError::unknown_capture,
          "first capture is dead (its slot reclaimed by the repeated reviews)");
    session.stop();
    untilStopped(session);
}

// A failed capture attempt (invalid identity) must not swallow the
// legitimate current review: the current handle still arms.
void failedCapturePreservesCurrentReview() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto current = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(current.has_value(), "current capture issued");
    check(!gate.capture(PlanIdentity{1, 1, 7, 0}, TakeSource::LocalForeground, true).has_value(),
          "unknown-query capture fails");
    check(!gate.capture(PlanIdentity{0, 1, 7, 1}, TakeSource::LocalForeground, true).has_value(),
          "unknown-run capture fails");
    const auto wrongGen = gate.armFresh(
        *current, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-preserved", 99});
    check(!wrongGen.ok && wrongGen.authorization == TakeError::wrong_generation &&
              wrongGen.freshness == FreshnessError::none,
          "wrong-generation rejection still does not burn the preserved review");
    check(gate.armFresh(*current, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-preserved", 1}).ok,
          "current review survives failed capture attempts");
    check(gate.stop().ok, "stop failed-capture scenario");
    session.stop();
    untilStopped(session);
}

// Owner cancel revokes exactly one unused review. Foreign and
// moved-from handles cancel nothing, a second cancel is a no-op,
// and cancelling a consumed handle does not expire an armed
// approval.
void ownerCancelRevokesOnlyThatReview() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2), otherTake(2);
    FreshTakeGate gate(take, session);
    FreshTakeGate otherGate(otherTake, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value() && gate.hasLiveCapture(), "capture live before cancel");
    check(!otherGate.cancelReview(*captured), "foreign gate cannot cancel this review");
    check(gate.hasLiveCapture(), "foreign cancel attempt changed nothing");
    FreshCapture moved = std::move(*captured);
    check(!gate.cancelReview(*captured), "moved-from handle cannot cancel");
    check(gate.cancelReview(moved), "owner cancels the live review");
    check(!gate.hasLiveCapture() && !gate.cancelReview(moved), "second cancel is a no-op");
    check(gate.armFresh(moved, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-cancelled", 1})
                  .freshness == FreshnessError::revoked,
          "cancelled capture is revoked, not merely unknown");
    check(take.authorization().nextGeneration() == 1, "cancelled capture consumed nothing");
    // Cancel on a consumed handle must not expire the approval.
    auto armed = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*armed, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-cancel-armed", 1}).ok,
          "fresh capture arms after a cancel");
    check(!gate.cancelReview(*armed), "consumed handle cannot be cancelled");
    check(gate.hasFreshApproval(), "cancel attempt on consumed handle keeps the approval");
    check(gate.stop().ok, "stop owner-cancel scenario");
    session.stop();
    untilStopped(session);
}

// revokeAllCaptures recovers slots held by dropped handles --
// the handle destructor deliberately does nothing, so only an
// explicit owner revoke (or a superseding capture / stop) frees
// them. A consumed entry is untouched by the revoke.
void revokeAllRecoversDroppedHandles() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    {
        auto dropped = gate.capture(identity(), TakeSource::LocalForeground, true);
        check(dropped.has_value(), "capture before drop");
    } // Handle destroyed; entry must stay live until owner acts.
    check(gate.hasLiveCapture(), "dropped handle still occupies a live entry");
    check(gate.revokeAllCaptures() == 1, "revoke recovers the dropped handle's slot");
    check(!gate.hasLiveCapture() && gate.revokeAllCaptures() == 0, "second revoke is a no-op");
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-revoked", 1}).ok,
          "new capture arms after revokeAll");
    check(gate.revokeAllCaptures() == 0 && gate.hasFreshApproval(),
          "revokeAll leaves the armed approval alone");
    check(gate.stop().ok, "stop revokeAll scenario");
    session.stop();
    untilStopped(session);
}

// >=32 open/close cycles recover through explicit owner cancel,
// and through revokeAll after dropping each handle, without
// exhausting the registry; a normal approval still arms after.
void repeatedExplicitCancelRecoversRegistry() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    for (std::size_t i = 0; i < kMaxIssuedCaptures + 8; ++i) {
        auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
        check(captured.has_value(), "capture in explicit-cancel loop");
        check(gate.cancelReview(*captured), "explicit cancel in loop");
        check(!gate.hasLiveCapture(), "no live capture after explicit cancel");
    }
    for (std::size_t i = 0; i < kMaxIssuedCaptures + 8; ++i) {
        auto dropped = gate.capture(identity(), TakeSource::LocalForeground, true);
        check(dropped.has_value(), "capture in drop/revoke loop");
        check(gate.revokeAllCaptures() == 1, "revoke after drop in loop");
    }
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-recovered", 1}).ok,
          "normal new approval arms after repeated cancel/revoke cycles");
    check(gate.stop().ok, "stop repeated-cancel scenario");
    session.stop();
    untilStopped(session);
}

// finish() is a terminal owner action too: it revokes an unused
// capture even though the idle coordinator reports wrong_state.
void gateFinishRevokesUnusedCapture() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "capture before gate finish");
    gate.finish();
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-after-finish", 1})
                  .freshness == FreshnessError::revoked,
          "capture revoked by gate finish");
    auto fresh = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(gate.armFresh(*fresh, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-after-finish-2", 1}).ok,
          "new capture arms after gate finish");
    check(gate.stop().ok, "stop after gate-finish scenario");
    session.stop();
    untilStopped(session);
}

// An unauthorized capture that is superseded or cancelled can
// never be edited into a foreground approval: the replacement
// foreground capture is the only one that can arm.
void supersededUnauthorizedCaptureCannotBecomeForeground() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto phone = gate.capture(identity(), TakeSource::Phone, false);
    auto foreground = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(phone.has_value() && foreground.has_value(), "phone and foreground captures issued");
    check(gate.armFresh(*phone, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-phone-edit", 1})
                  .freshness == FreshnessError::superseded,
          "superseded Phone capture cannot be edited into foreground");
    check(gate.armFresh(*foreground, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-foreground", 1}).ok,
          "replacement foreground capture arms");
    check(gate.stop().ok, "stop superseded-unauthorized scenario");
    session.stop();
    untilStopped(session);
}


// planReceiptSnapshot is read-only: repeated snapshots agree, show
// a lagging applied receipt without advancing it, and the gate's
// capture/arm/bind/begin all work from snapshots alone. The
// owner's normal poll still sees the live run afterwards, and a
// snapshot-only observation of a terminal state does not disturb
// the terminal poll or a restart.
void planReceiptSnapshotIsReadOnlyForGateAndPoll() {
    Session session;
    const auto idle = session.planReceiptSnapshot();
    check(idle.phase == Phase::idle && idle.runEpoch == 0 && idle.planAccepted == 0 &&
              idle.planApplied == 0,
          "snapshot before any run must be idle and unknown");
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    const auto first = session.planReceiptSnapshot();
    const auto second = session.planReceiptSnapshot();
    check(first.phase == Phase::running && first.runEpoch != 0 &&
              first.planAccepted == 1 && first.planApplied == 1,
          "snapshot must report the live run");
    check(first.phase == second.phase && first.runEpoch == second.runEpoch &&
              first.planAccepted == second.planAccepted && first.planApplied == second.planApplied,
          "repeated snapshots must be identical");
    // Lagging applied receipt, observed through snapshots only.
    check(session.apply(mutedMatrix()) == 2, "second plan issued serial 2");
    const auto lagging = session.planReceiptSnapshot();
    check(lagging.planAccepted == 2 && lagging.planApplied == 1,
          "snapshot must show accepted ahead of applied, not advance it");
    untilApplied(session, 2, "second plan not applied after snapshots");
    MemorySink programme, host;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "gate capture from snapshots must succeed");
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-snap", 1}).ok,
          "gate arm from snapshots must succeed");
    check(gate.bindFresh(programmeHost(programme, host), "fresh-snap", 1, identity()).ok,
          "gate bind from snapshots must succeed");
    const auto begun = gate.beginFresh(1, identity());
    check(begun.ok && begun.ticket.has_value(), "gate begin from snapshots must succeed");
    check(gate.finish().ok, "finish snapshot-driven take");
    // The normal poll still delivers the live run after gate work.
    const Status after = session.poll();
    check(after.phase == Phase::running && after.runEpoch != 0 && after.planApplied == 2,
          "normal poll after snapshot checks lost the live run");
    session.stop();
    untilStopped(session);
}

// A stop observed only through snapshots (and the gate's own
// snapshot checks) poisons the capture without any Session::poll()
// between stop and armFresh: the gate must not need a draining
// poll to see the terminal state, and the capture must not revive
// on the restarted run's re-issued serial 1.
void gateSeesTerminalThroughSnapshotWithoutPoll() {
    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.capture(identity(), TakeSource::LocalForeground, true);
    check(captured.has_value(), "capture before snapshot-only stop");
    session.stop();
    // No session.poll() here: snapshot-only terminal observation.
    const auto afterStop = gate.armFresh(
        *captured, identity(),
        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-snap-stop", 1});
    check(!afterStop.ok && afterStop.freshness == FreshnessError::not_running,
          "gate must reject a stopped run via snapshot, not poll");
    check(take.status().phase == CoordinatorPhase::idle &&
              take.authorization().nextGeneration() == 1,
          "snapshot terminal rejection consumed nothing");
    // The snapshot deliberately did not join the terminal worker:
    // only the owner's poll() does that, and only then may a
    // restart begin. That is exactly the event a draining gate
    // poll would have stolen from the real owner.
    untilStopped(session); // Owner polls (and joins) only now, after the gate already rejected.
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "restarted plan not applied");
    check(gate.armFresh(*captured, identity(),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-snap-stop", 1})
                  .freshness == FreshnessError::poisoned,
          "restarted serial 1 must not revive the snapshot-poisoned capture");
    session.stop();
    untilStopped(session);
}


// Owner observation: the pure predicate requires every native
// owner condition at once, and captureFromOwner only forwards
// LocalForeground/true through the snapshot-checked capture.
// Fabricated observations here are the test-only device: each
// single failing condition blocks issuance and leaves the
// current review untouched.
void ownerObservationPureContract() {
    const OwnerObservation good{true, true, true, 1, 1, 7, true, true, true, false, false, false}; // binding 7 matches identity() below
    check(ownerObservationAllowsFreshReview(good), "all-good observation must be admitted");
    const auto blocked = [&](auto mutate) {
        OwnerObservation observation = good;
        mutate(observation);
        return !ownerObservationAllowsFreshReview(observation);
    };
    check(blocked([](OwnerObservation& o) { o.running = false; }), "not running blocks");
    check(blocked([](OwnerObservation& o) { o.foreground = false; }), "non-foreground blocks");
    check(blocked([](OwnerObservation& o) { o.reviewable = false; }), "unreviewable blocks");
    check(blocked([](OwnerObservation& o) { o.receiptPresent = false; }), "missing receipt blocks");
    check(blocked([](OwnerObservation& o) { o.receiptConfirmed = false; }), "unconfirmed receipt blocks");
    check(blocked([](OwnerObservation& o) { o.receiptMatches = false; }), "mismatched receipt blocks");
    check(blocked([](OwnerObservation& o) { o.transferPending = true; }), "pending transfer blocks");
    check(blocked([](OwnerObservation& o) { o.unavailable = true; }), "unavailable port blocks");
    check(blocked([](OwnerObservation& o) { o.holdGate = true; }), "hold gate blocks");
    check(!ownerObservationAllowsFreshReview(OwnerObservation{}), "empty observation blocks");

    Session session;
    session.start({}, baseMatrix(), true);
    untilApplied(session, 1, "initial plan not applied");
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, session);
    auto captured = gate.captureFromOwner(identity(1, 1, 7, 1), good);
    check(captured.has_value(), "good observation captures");
    // Identity/observation mismatch blocks without touching the live review.
    check(!gate.captureFromOwner(identity(1, 1, 8, 1), good).has_value(),
          "identity/observation binding mismatch blocks");
    check(!gate.captureFromOwner(identity(1, 1, 7, 1),
                                 OwnerObservation{true, false, true, 1, 1, 7, true, true, true, false, false, false})
              .has_value(),
          "non-foreground observation blocks");
    check(gate.armFresh(*captured, identity(1, 1, 7, 1),
                        ArmRequest{TakeSource::LocalForeground, true, roster(), "fresh-owner", 1}).ok,
          "original owner capture still arms after blocked attempts");
    check(gate.stop().ok, "stop owner-observation scenario");
    session.stop();
    untilStopped(session);
}

} // namespace

int main() try {
    captureBeforeStartReturnsNullopt();
    happyPathFreshApprovalRunsAndSeals();
    nonForegroundAndUnconfirmedNeverReachGate();
    gateRejectionDoesNotBurnCapture();
    supersededSerialPoisonsCapture();
    terminationPoisonsAndRestartCannotRevive();
    identityAndQueryChangesBlockBindAndBegin();
    unobservedRestartReissuesSerial1WithNewEpoch();
    wrongIssuerCannotUseAnotherGatesCapture();
    movedFromHandleFailsClosedAndMovedHandleArmsOnce();
    recordedApprovalCannotBeEditedIntoForeground();
    consumedCaptureCannotRearmAfterStop();
    queryChangeAtArmPoisonsCapture();
    captureRegistryIsSingleLiveAndReclaimsDeadSlots();
    newCaptureSupersedesUnusedCapture();
    gateStopRevokesUnusedCaptureSameEpochSerial();
    gateCancelRevokesUnusedCaptureSameEpochSerial();
    repeatedCapturesDoNotExhaustRegistry();
    failedCapturePreservesCurrentReview();
    ownerCancelRevokesOnlyThatReview();
    revokeAllRecoversDroppedHandles();
    repeatedExplicitCancelRecoversRegistry();
    gateFinishRevokesUnusedCapture();
    supersededUnauthorizedCaptureCannotBecomeForeground();
    planReceiptSnapshotIsReadOnlyForGateAndPoll();
    gateSeesTerminalThroughSnapshotWithoutPoll();
    ownerObservationPureContract();
    std::cout << "take_plan_freshness: foreground approval freshness over real Session receipts ok\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
