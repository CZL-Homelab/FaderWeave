// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::take_authorization. No devices,
// permissions, files or audio: compile directly with g++ -std=c++20.
#include "audio/take_authorization.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
using namespace fw::take_authorization;

// A gate owns one issuer identity: copying or moving it would
// duplicate the issuer (and the live ticket it names), breaking
// the uniqueness that separates independent gates.
static_assert(!std::is_copy_constructible_v<TakeAuthorization>,
              "gate must not be copy-constructible");
static_assert(!std::is_copy_assignable_v<TakeAuthorization>,
              "gate must not be copy-assignable");
static_assert(!std::is_move_constructible_v<TakeAuthorization>,
              "gate must not be move-constructible");
static_assert(!std::is_move_assignable_v<TakeAuthorization>,
              "gate must not be move-assignable");

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkEq(std::uint64_t got, std::uint64_t want, const char* message) {
    if (got != want) throw std::runtime_error(message);
}

void checkError(TakeResult result, TakeError want, const char* message) {
    check(!result.ok && result.error == want, message);
}

std::array<TakeTrack, 2> twoTracks() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host)};
}

ArmRequest request(TakeSource source, bool confirmed, std::span<const TakeTrack> roster,
                   std::string destination, std::uint64_t expectedGeneration) {
    return ArmRequest{source, confirmed, roster, std::move(destination), expectedGeneration};
}

void happyPath() {
    check(kMaxTakeTracks == 3, "kMaxTakeTracks is 3");
    check(kDestinationHistoryCapacity == 64, "destination history is bounded at 64");
    TakeAuthorization auth;
    check(auth.state() == TakeState::Stopped, "initial state is Stopped");
    checkEq(auth.generation(), 0, "no generation issued initially");
    checkEq(auth.nextGeneration(), 1, "first expected generation is 1");
    check(!auth.currentTicket().valid(), "no ticket initially");
    check(!auth.lastFinishedPlan().has_value(), "no finished plan initially");

    const auto roster = twoTracks();
    const auto armed = auth.arm(request(TakeSource::LocalForeground, true, roster, "take-1", 1));
    check(armed.ok && armed.error == TakeError::none, "local foreground arm succeeds");
    check(auth.state() == TakeState::Armed, "valid approval arms");
    checkEq(auth.generation(), 1, "arm issues generation 1");
    checkEq(auth.nextGeneration(), 2, "generation is consumed by the arm");
    const auto plan = auth.armedPlan();
    check(plan.has_value() && plan->destination == "take-1" && plan->generation == 1,
          "armed plan carries destination and generation");
    check(plan.has_value() && plan->trackCount == 2 && plan->roster()[0].kind == TrackKind::Programme &&
              plan->roster()[1].kind == TrackKind::Host,
          "armed plan preserves roster order");
    check(auth.currentPlan().has_value(), "current plan visible while armed");

    const auto begun = auth.begin(1);
    check(begun.ok && begun.ticket.valid(), "begin with armed generation succeeds");
    checkEq(begun.ticket.generation, 1, "ticket binds generation 1");
    checkEq(begun.ticket.serial, 1, "first ticket serial is 1");
    check(auth.state() == TakeState::Running, "begin runs");
    check(auth.currentTicket() == begun.ticket, "current ticket is the issued ticket");
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "other", 2)).error ==
              TakeError::wrong_state,
          "re-arm while running is rejected");

    const auto accepted = auth.accept(begun.ticket, 480);
    check(accepted.ok, "accept first block");
    checkEq(auth.acceptedFrames(), 480, "frame counter advances");
    check(auth.accept(begun.ticket, 480).ok, "accept second block");
    checkEq(auth.acceptedFrames(), 960, "frame counter accumulates");

    check(auth.finish().ok, "finish succeeds");
    check(auth.state() == TakeState::Finished, "finish moves to Finished");
    checkEq(auth.acceptedFrames(), 960, "finished take retains accepted count");
    check(!auth.currentTicket().valid(), "finish invalidates the ticket");
    check(!auth.armedPlan().has_value(), "no armed plan after finish");
    const auto finished = auth.lastFinishedPlan();
    check(finished.has_value() && finished->destination == "take-1" && finished->generation == 1 &&
              finished->trackCount == 2,
          "finished plan retained as history");

    check(auth.stop().ok, "stop after finish succeeds");
    check(auth.state() == TakeState::Stopped, "stop returns to Stopped");
    checkEq(auth.acceptedFrames(), 0, "stop resets the frame counter");
    check(auth.lastFinishedPlan().has_value(), "finished plan survives stop");
    check(auth.stop().ok, "stop from Stopped is an idempotent no-op");
}

void staleTicketAfterFinish() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "stale-1", 1)).ok, "arm");
    const auto ticket = auth.begin(1).ticket;
    check(auth.accept(ticket, 480).ok, "accept before finish");
    check(auth.finish().ok, "finish");
    const TakeStatus before = auth.status();
    checkError(auth.accept(ticket, 480), TakeError::stale_ticket, "stale ticket refused after finish");
    check(auth.status() == before, "stale accept leaves state untouched");
    checkEq(auth.acceptedFrames(), 480, "stale accept does not advance frames");
    check(auth.stop().ok, "stop");
    checkError(auth.accept(ticket, 480), TakeError::stale_ticket, "ticket stays dead after stop");
}

void wrongGeneration() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    const TakeStatus initial = auth.status();
    checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, "gen-1", 0)),
               TakeError::wrong_generation, "arm with generation 0 rejected");
    check(auth.status() == initial, "wrong-generation arm leaves state untouched");
    checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, "gen-1", 2)),
               TakeError::wrong_generation, "arm skipping a generation rejected");
    check(auth.status() == initial, "skipped-generation arm leaves state untouched");

    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "gen-1", 1)).ok, "arm generation 1");
    const TakeStatus armed = auth.status();
    const auto wrong = auth.begin(2);
    check(!wrong.ok && wrong.error == TakeError::wrong_generation && !wrong.ticket.valid(),
          "begin with wrong generation refused");
    check(auth.status() == armed, "wrong-generation begin leaves state untouched");
    check(!auth.begin(0).ok, "begin with generation 0 refused");
    check(auth.begin(1).ok, "begin with armed generation succeeds");
}

void nonLocalSourcesRejected() {
    const auto roster = twoTracks();
    for (const TakeSource source :
         {TakeSource::Scene, TakeSource::Phone, TakeSource::Macro, TakeSource::Reconnect}) {
        TakeAuthorization auth;
        const TakeStatus initial = auth.status();
        checkError(auth.arm(request(source, true, roster, "src-1", 1)), TakeError::wrong_source,
                   "non-local-foreground source rejected");
        check(auth.status() == initial, "non-local arm leaves state untouched");
        check(!auth.destinationUsed("src-1"), "rejected arm reserves no destination");
        checkEq(auth.nextGeneration(), 1, "rejected arm consumes no generation");
    }
    TakeAuthorization auth;
    checkError(auth.arm(request(static_cast<TakeSource>(99), true, roster, "src-x", 1)),
               TakeError::wrong_source, "unknown source value rejected");
}

void duplicateAndPathDestinationsRejected() {
    const auto roster = twoTracks();
    {
        TakeAuthorization auth;
        check(auth.arm(request(TakeSource::LocalForeground, true, roster, "dup-1", 1)).ok, "first arm");
        check(auth.begin(1).ok, "begin");
        check(auth.finish().ok, "finish");
        check(auth.stop().ok, "stop");
        const TakeStatus before = auth.status();
        checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, "dup-1", 2)),
                   TakeError::destination_duplicate, "duplicate destination rejected");
        check(auth.status() == before, "duplicate arm leaves state untouched");
        check(auth.arm(request(TakeSource::LocalForeground, true, roster, "dup-2", 2)).ok,
              "fresh destination with fresh generation arms");
    }
    {
        // A destination reserved by an armed take is already used,
        // even if the take is stopped before it runs.
        TakeAuthorization auth;
        check(auth.arm(request(TakeSource::LocalForeground, true, roster, "held-1", 1)).ok, "arm held");
        check(auth.stop().ok, "stop armed take");
        checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, "held-1", 2)),
                   TakeError::destination_duplicate, "armed destination stays used after stop");
    }
    for (const std::string_view bad : {std::string_view("a/b"), std::string_view("a\\b"),
                                       std::string_view("/abs"), std::string_view("C:take"),
                                       std::string_view("C:/take"), std::string_view("take:alt"),
                                       std::string_view("../take"), std::string_view("take..1"),
                                       std::string_view(".hidden"), std::string_view("take."),
                                       std::string_view("take 1"), std::string_view("take*1"),
                                       std::string_view("take/1.wav"), std::string_view(".."),
                                       std::string_view("take\t1")}) {
        TakeAuthorization auth;
        const TakeStatus initial = auth.status();
        checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, std::string(bad), 1)),
                   TakeError::destination_path_like, "path-like destination rejected");
        check(auth.status() == initial, "path-like arm leaves state untouched");
    }
    {
        TakeAuthorization auth;
        checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, "", 1)),
                   TakeError::destination_empty, "empty destination rejected");
    }
    for (const std::string_view reserved :
         {std::string_view("CON"), std::string_view("con"), std::string_view("NUL"),
          std::string_view("COM1"), std::string_view("lpt9"), std::string_view("AUX"),
          std::string_view("CON.wav"), std::string_view("nul.txt")}) {
        TakeAuthorization auth;
        checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, std::string(reserved), 1)),
                   TakeError::destination_reserved, "reserved device name rejected");
    }
    for (const std::string_view good :
         {std::string_view("take-1.wav"), std::string_view("stem_2027-01-02"),
          std::string_view("take.2027")}) {
        TakeAuthorization auth;
        check(auth.arm(request(TakeSource::LocalForeground, true, roster, std::string(good), 1)).ok,
              "safe destination id accepted");
    }
}

void rosterRejections() {
    const auto roster = twoTracks();
    {
        TakeAuthorization auth;
        const TakeStatus initial = auth.status();
        checkError(auth.arm(request(TakeSource::LocalForeground, true, std::span<const TakeTrack>{}, "r-1", 1)),
                   TakeError::roster_empty, "empty roster rejected");
        check(auth.status() == initial, "empty roster leaves state untouched");
    }
    {
        TakeAuthorization auth;
        const std::array<TakeTrack, 4> oversized = {
            TakeTrack::reviewedTrack(TrackKind::Programme), TakeTrack::reviewedTrack(TrackKind::Host),
            TakeTrack::reviewedTrack(TrackKind::Guest), TakeTrack::reviewedTrack(TrackKind::Programme)};
        checkError(auth.arm(request(TakeSource::LocalForeground, true, oversized, "r-1", 1)),
                   TakeError::roster_too_many, "oversized roster rejected");
    }
    {
        TakeAuthorization auth;
        const std::array<TakeTrack, 2> duplicate = {TakeTrack::reviewedTrack(TrackKind::Programme),
                                                    TakeTrack::reviewedTrack(TrackKind::Programme)};
        checkError(auth.arm(request(TakeSource::LocalForeground, true, duplicate, "r-1", 1)),
                   TakeError::roster_duplicate, "duplicate track rejected");
    }
    {
        TakeAuthorization auth;
        const std::array<TakeTrack, 2> unreviewed = {TakeTrack::reviewedTrack(TrackKind::Programme),
                                                     TakeTrack::unreviewed(TrackKind::Host)};
        const TakeStatus initial = auth.status();
        checkError(auth.arm(request(TakeSource::LocalForeground, true, unreviewed, "r-1", 1)),
                   TakeError::roster_unreviewed, "unreviewed track rejected");
        check(auth.status() == initial, "unreviewed roster leaves state untouched");
    }
    {
        TakeAuthorization auth;
        const std::array<TakeTrack, 1> unknown = {TakeTrack::reviewedTrack(static_cast<TrackKind>(99))};
        checkError(auth.arm(request(TakeSource::LocalForeground, true, unknown, "r-1", 1)),
                   TakeError::roster_unknown_kind, "unknown track kind rejected");
    }
    {
        TakeAuthorization auth;
        const TakeStatus initial = auth.status();
        checkError(auth.arm(request(TakeSource::LocalForeground, false, roster, "r-1", 1)),
                   TakeError::unconfirmed, "unconfirmed arm rejected");
        check(auth.status() == initial, "unconfirmed arm leaves state untouched");
    }
}

void beginWithoutApproval() {
    const auto roster = twoTracks();
    TakeAuthorization auth;
    const auto begun = auth.begin(1);
    check(!begun.ok && begun.error == TakeError::not_armed && !begun.ticket.valid(),
          "begin without approval rejected");
    check(auth.state() == TakeState::Stopped, "begin without approval leaves Stopped");
    checkError(auth.arm(request(TakeSource::Phone, true, roster, "ba-1", 1)), TakeError::wrong_source,
               "phone arm rejected");
    check(auth.begin(1).error == TakeError::not_armed, "rejected arm grants no begin");
    checkError(auth.fail(), TakeError::wrong_state, "fail without a run rejected");
    checkError(auth.finish(), TakeError::wrong_state, "finish without a run rejected");
}

void acceptRejectionsDoNotAdvance() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "acc-1", 1)).ok, "arm");
    const auto ticket = auth.begin(1).ticket;
    checkError(auth.accept(ticket, 0), TakeError::bad_frame_count, "zero frames refused");
    checkEq(auth.acceptedFrames(), 0, "zero-frame refusal does not advance");
    checkError(auth.accept(TakeTicket{1, 999}, 10), TakeError::stale_ticket, "wrong serial refused");
    checkError(auth.accept(TakeTicket{2, 1}, 10), TakeError::stale_ticket, "wrong generation ticket refused");
    checkError(auth.accept(TakeTicket{}, 10), TakeError::stale_ticket, "empty ticket refused");
    checkEq(auth.acceptedFrames(), 0, "stale tickets do not advance");
    check(auth.accept(ticket, kMaxTakeFrames).ok, "capacity-sized accept succeeds");
    checkError(auth.accept(ticket, 1), TakeError::bad_frame_count, "accept past capacity refused");
    checkEq(auth.acceptedFrames(), static_cast<std::uint64_t>(kMaxTakeFrames),
            "capacity refusal does not advance");
    check(auth.state() == TakeState::Running, "accept refusals keep the take running");
}

void failInvalidatesAndRetainsPrevious() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "first", 1)).ok, "arm first");
    check(auth.begin(1).ok, "begin first");
    check(auth.accept(auth.currentTicket(), 480).ok, "accept first");
    check(auth.finish().ok, "finish first");
    check(auth.stop().ok, "stop first");

    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "second", 2)).ok, "arm second");
    const auto secondTicket = auth.begin(2).ticket;
    check(auth.accept(secondTicket, 100).ok, "accept second");
    check(auth.fail().ok, "fail transitions");
    check(auth.state() == TakeState::Failed, "fault moves to Failed");
    check(auth.status().lastError == TakeError::fault, "failure reason recorded");
    check(!auth.currentTicket().valid(), "fail invalidates the ticket");
    checkEq(auth.acceptedFrames(), 100, "failed take retains its accepted count");
    check(auth.lastFinishedPlan().has_value() && auth.lastFinishedPlan()->destination == "first",
          "failed take does not overwrite the previous finished plan");
    checkError(auth.accept(secondTicket, 10), TakeError::stale_ticket, "failed ticket is dead");
    checkEq(auth.acceptedFrames(), 100, "dead ticket does not advance the failed take");

    check(auth.stop().ok, "stop after failure");
    check(auth.state() == TakeState::Stopped, "stop after failure returns to Stopped");
    check(auth.status().lastError == TakeError::none, "stop clears the failure reason");
    const auto retained = auth.lastFinishedPlan();
    check(retained.has_value() && retained->destination == "first" && retained->generation == 1,
          "previous finished plan retained after failure and stop");
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "third", 3)).ok,
          "fresh approval and generation after failure");
}

void failFromArmed() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "pre-fail", 1)).ok, "arm");
    check(auth.fail().ok, "fault while armed transitions");
    check(auth.state() == TakeState::Failed, "armed fault moves to Failed");
    check(auth.stop().ok, "stop after armed fault");
    check(auth.state() == TakeState::Stopped, "stop restores Stopped");
    check(!auth.lastFinishedPlan().has_value(), "armed fault leaves no finished plan");
    check(auth.destinationUsed("pre-fail"), "failed arm destination stays used");
}

void generationMonotonicAndOldTicketDead() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "m-1", 1)).ok, "arm take 1");
    const auto firstTicket = auth.begin(1).ticket;
    check(auth.accept(firstTicket, 10).ok, "accept take 1");
    check(auth.finish().ok, "finish take 1");
    check(auth.stop().ok, "stop take 1");

    checkEq(auth.nextGeneration(), 2, "next generation is 2 for the second take");
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "m-2", 2)).ok, "arm take 2");
    checkEq(auth.generation(), 2, "second take issues generation 2");
    const auto secondTicket = auth.begin(2).ticket;
    check(secondTicket != firstTicket, "new take issues a new ticket");
    checkEq(secondTicket.serial, 2, "serial is monotonic");
    checkError(auth.accept(firstTicket, 10), TakeError::stale_ticket, "old ticket dead on the new take");
    checkEq(auth.acceptedFrames(), 0, "old ticket does not advance the new take");
    check(auth.accept(secondTicket, 10).ok, "new ticket accepted");
    check(auth.finish().ok, "finish take 2");
    check(auth.stop().ok, "stop take 2");
    check(auth.lastFinishedPlan().has_value() && auth.lastFinishedPlan()->generation == 2,
          "last finished plan is the second take");
    checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, "m-1b", 2)),
               TakeError::wrong_generation, "replaying an old generation rejected");
}

void stopFromArmedConsumesGeneration() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "held", 1)).ok, "arm");
    check(auth.stop().ok, "stop from Armed disarms");
    check(auth.state() == TakeState::Stopped, "disarm returns to Stopped");
    check(!auth.armedPlan().has_value(), "disarm clears the armed plan");
    checkEq(auth.generation(), 1, "armed generation was issued");
    checkError(auth.arm(request(TakeSource::LocalForeground, true, roster, "held-2", 1)),
               TakeError::wrong_generation, "issued generation is never reused");
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "held-2", 2)).ok,
          "next generation arms after disarm");
}

void destinationHistoryBounded() {
    TakeAuthorization auth;
    const auto roster = twoTracks();
    for (unsigned i = 0; i <= kDestinationHistoryCapacity; ++i) {
        const std::string destination = "h-" + std::to_string(i);
        check(auth.arm(request(TakeSource::LocalForeground, true, roster, destination,
                               auth.nextGeneration()))
                  .ok,
              "arm within history bound");
        check(auth.stop().ok, "stop within history bound");
    }
    checkEq(auth.usedDestinationCount(), kDestinationHistoryCapacity, "history stays at the bound");
    const auto history = auth.destinationHistory();
    check(history.size() == kDestinationHistoryCapacity, "history span is bounded");
    check(history.front() == "h-1", "oldest destination evicted once full");
    check(history.back() == "h-64", "newest destination retained");
    check(!auth.destinationUsed("h-0"), "evicted destination is no longer remembered");
    check(auth.destinationUsed("h-64"), "newest destination remembered");
    check(auth.arm(request(TakeSource::LocalForeground, true, roster, "h-0", auth.nextGeneration())).ok,
          "evicted destination may be armed again");
}

// There is no clone operation: a freshly constructed gate is a
// new, unauthorized gate. It gets a new issuer, starts Stopped
// with no ticket, and accepts nothing from the gate it replaces --
// even though both start at generation 1 / serial 1.
void freshGateCarriesNoInheritedAuthorization() {
    const auto roster = twoTracks();
    TakeAuthorization a;
    check(a.arm(request(TakeSource::LocalForeground, true, roster, "fresh-a", 1)).ok, "arm gate A");
    const auto ticketA = a.begin(1).ticket;
    check(ticketA.issuer == a.issuer() && ticketA.issuer != 0, "gate A ticket carries its issuer");

    TakeAuthorization fresh;
    check(fresh.issuer() != 0 && fresh.issuer() != a.issuer(),
          "fresh gate gets a new, distinct issuer");
    check(fresh.state() == TakeState::Stopped, "fresh gate starts Stopped");
    checkEq(fresh.nextGeneration(), 1, "fresh gate restarts generations");
    check(!fresh.currentTicket().valid(), "fresh gate has no ticket");
    check(!fresh.armedPlan().has_value() && !fresh.lastFinishedPlan().has_value(),
          "fresh gate inherits no plan or history");
    check(!fresh.destinationUsed("fresh-a"), "fresh gate inherits no destination history");
    checkError(fresh.accept(ticketA, 10), TakeError::stale_ticket,
               "replaced gate's ticket is refused by the fresh gate");
    checkEq(fresh.acceptedFrames(), 0, "refused ticket moves no counter on the fresh gate");
    check(a.accept(ticketA, 10).ok, "original gate still accepts its own ticket");
    checkEq(a.acceptedFrames(), 10, "original gate counter advances independently");
}

void foreignGateTicketWithSameGenerationAndSerialRefused() {
    const auto roster = twoTracks();
    TakeAuthorization a, b;
    check(a.issuer() != 0 && b.issuer() != 0, "both gates have non-zero issuers");
    check(a.issuer() != b.issuer(), "independent gates have distinct issuers");
    check(a.arm(request(TakeSource::LocalForeground, true, roster, "a-1", 1)).ok, "arm gate A");
    check(b.arm(request(TakeSource::LocalForeground, true, roster, "b-1", 1)).ok, "arm gate B");
    const auto ticketA = a.begin(1).ticket;
    const auto ticketB = b.begin(1).ticket;
    checkEq(ticketA.generation, ticketB.generation, "both first takes share generation 1");
    checkEq(ticketA.serial, ticketB.serial, "both first takes share serial 1");
    check(ticketA != ticketB, "issuers make the tickets distinct");
    check(a.status().issuer == a.issuer() && b.status().issuer == b.issuer(),
          "status reports the gate issuer");
    checkError(a.accept(ticketB, 10), TakeError::stale_ticket, "foreign ticket refused by gate A");
    checkEq(a.acceptedFrames(), 0, "foreign ticket moves no counter on gate A");
    checkError(b.accept(ticketA, 10), TakeError::stale_ticket, "foreign ticket refused by gate B");
    checkEq(b.acceptedFrames(), 0, "foreign ticket moves no counter on gate B");
    check(a.accept(ticketA, 10).ok, "own ticket still accepted by gate A");
    check(b.accept(ticketB, 10).ok, "own ticket still accepted by gate B");
}

} // namespace

int main() {
    try {
        happyPath();
        staleTicketAfterFinish();
        wrongGeneration();
        nonLocalSourcesRejected();
        duplicateAndPathDestinationsRejected();
        rosterRejections();
        beginWithoutApproval();
        acceptRejectionsDoNotAdvance();
        failInvalidatesAndRetainsPrevious();
        failFromArmed();
        generationMonotonicAndOldTicketDead();
        stopFromArmedConsumesGeneration();
        destinationHistoryBounded();
        foreignGateTicketWithSameGenerationAndSerialRefused();
        freshGateCarriesNoInheritedAuthorization();
        std::cout << "take authorization: approval, generations, tickets, destinations ok\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
