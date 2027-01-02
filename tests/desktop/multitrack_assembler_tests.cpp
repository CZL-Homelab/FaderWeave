// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::multitrack_assembler. No
// devices, permissions, files, audio or threads: compile directly
// with
//   g++ -std=c++20 -Iapps/native tests/desktop/multitrack_assembler_tests.cpp -o multitrack_assembler_tests
// The assembler is exercised only against the real
// MultiTrackStaging. Synthetic distinct payloads per track make a
// swapped, duplicated or zero-filled submission visible. This is
// device-independent: chunks assert a shared clock domain, but no
// real asynchronous clock synchronisation is claimed.
#include "audio/multitrack_assembler.hpp"

#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <memory>
#include <vector>

namespace {

using namespace fw;
using namespace fw::multitrack_assembler;
using namespace fw::multitrack_staging;
using namespace fw::take_authorization;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void checkEq(std::uint64_t got, std::uint64_t want, const char* message) {
    if (got != want) throw std::runtime_error(message);
}
void checkErr(const AssemblerResult& result, AssemblerError want, const char* message) {
    if (result.ok || result.error != want || result.committed)
        throw std::runtime_error(message);
}

std::vector<std::uint8_t> pattern(std::uint32_t count, std::size_t bytesPerFrame, std::uint8_t seed) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count) * bytesPerFrame);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i & 0xFF));
    return bytes;
}
std::vector<std::uint8_t> toVec(std::span<const std::uint8_t> span) {
    return std::vector<std::uint8_t>(span.begin(), span.end());
}
const ClockDomain kDomain{42, true};

std::array<TakeTrack, 2> programmeHost() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host)};
}
std::array<TakeTrack, 3> programmeHostGuest() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host),
            TakeTrack::reviewedTrack(TrackKind::Guest)};
}

std::unique_ptr<SameClockStemAssembler> boundAssembler(MultiTrackStaging& staging,
                                                       std::uint32_t bytesPerFrame,
                                                       std::uint32_t framesPerBlock,
                                                       const TakeTicket& ticket,
                                                       std::span<const TakeTrack> roster) {
    auto assembler = std::make_unique<SameClockStemAssembler>(staging, bytesPerFrame, framesPerBlock);
    check(assembler->bind(1, ticket, kDomain, roster), "bind generation 1");
    return assembler;
}

void twoTrackOutOfOrderSamePeriodAssemblesOnceInPlanOrder() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 7, 111};
    check(staging.start(1, ticket), "staging starts on the real ticket");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);
    const auto first = assembler->accept(ticket, kDomain, TrackKind::Host, h, 0, 4, true);
    check(first.ok && !first.committed && first.error == AssemblerError::none,
          "first (Host) chunk stored, not committed");
    checkEq(staging.status().pending, 0, "incomplete interval enqueues nothing");
    checkEq(assembler->status().presentTracks, 1, "one track pending");

    const auto second = assembler->accept(ticket, kDomain, TrackKind::Programme, p, 0, 4);
    check(second.ok && second.committed, "completing chunk commits exactly once");
    checkEq(staging.status().pending, 1, "one block staged");
    checkEq(staging.status().enqueued, 1, "exactly one tryEnqueue happened");
    checkEq(assembler->status().expectedFirstFrame, 4, "next interval is frames 4..7");

    StagedBlockView view;
    check(staging.tryDequeue(view), "dequeue assembled block");
    checkEq(view.firstFrame, 0, "block frame 0");
    checkEq(view.count, 4, "block count 4");
    check(toVec(view.tracks[0]) == p && toVec(view.tracks[1]) == h,
          "payloads in plan order despite Host arriving first");
    check(!view.muted[0] && view.muted[1], "per-chunk mute snapshot travels with the block");
}

void threeTrackOutOfOrderSamePeriodAssemblesOnce() {
    MultiTrackStaging staging(4, 3, 2, 8);
    const TakeTicket ticket{1, 3, 222};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHostGuest());

    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77), g = pattern(4, 2, 0xC3);
    check(!assembler->accept(ticket, kDomain, TrackKind::Guest, g, 0, 4).committed, "Guest first");
    check(!assembler->accept(ticket, kDomain, TrackKind::Programme, p, 0, 4).committed,
          "Programme second");
    checkEq(staging.status().pending, 0, "two of three tracks still enqueue nothing");
    const auto last = assembler->accept(ticket, kDomain, TrackKind::Host, h, 0, 4);
    check(last.ok && last.committed, "third track commits");
    StagedBlockView view;
    check(staging.tryDequeue(view) && view.trackCount == 3, "three-track block dequeued");
    check(toVec(view.tracks[0]) == p && toVec(view.tracks[1]) == h && toVec(view.tracks[2]) == g,
          "three payloads kept separate in plan order");
}

void duplicateRejectedAndFirstPayloadWins() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 1, 9};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p = pattern(4, 2, 0x11), hFirst = pattern(4, 2, 0x77), hSecond = pattern(4, 2, 0x99);
    check(assembler->accept(ticket, kDomain, TrackKind::Host, hFirst, 0, 4).ok, "Host stored");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, hSecond, 0, 4),
             AssemblerError::duplicate_track, "duplicate Host for the same interval rejected");
    checkEq(staging.status().pending, 0, "duplicate enqueued nothing");
    const auto done = assembler->accept(ticket, kDomain, TrackKind::Programme, p, 0, 4);
    check(done.committed, "original interval still completes after a duplicate");
    StagedBlockView view;
    check(staging.tryDequeue(view) && toVec(view.tracks[1]) == hFirst,
          "first payload kept; duplicate did not overwrite");
}

void crossDomainUntrustedAndUnknownKindRejectedWithoutMutation() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 1, 9};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);
    checkErr(assembler->accept(ticket, ClockDomain{43, true}, TrackKind::Host, h, 0, 4),
             AssemblerError::wrong_clock_domain, "different clock domain rejected");
    checkErr(assembler->accept(ticket, ClockDomain{42, false}, TrackKind::Host, h, 0, 4),
             AssemblerError::untrusted_clock_domain, "untrusted domain with the right id rejected");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Guest, h, 0, 4),
             AssemblerError::unknown_kind, "kind outside the roster rejected");
    checkErr(assembler->accept(ticket, kDomain, static_cast<TrackKind>(99), h, 0, 4),
             AssemblerError::unknown_kind, "unknown kind value rejected");
    checkEq(assembler->status().presentTracks, 0, "rejections stored nothing");
    checkEq(staging.status().pending, 0, "rejections enqueued nothing");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h, 0, 4).ok, "correct Host still accepted");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p, 0, 4).committed,
          "interval completes after cross-domain attempts");
}

void skipWrongLengthAndStaleTicketRejected() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 5, 55};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h, 4, 4),
             AssemblerError::wrong_frame_range, "skipped interval (firstFrame 4 first) rejected");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h, 0, 2),
             AssemblerError::wrong_frame_range, "count other than the fixed period rejected");
    const auto shortPayload = pattern(3, 2, 0x77);
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, shortPayload, 0, 4),
             AssemblerError::bad_length, "payload shorter than count * bytesPerFrame rejected");
    checkErr(assembler->accept(TakeTicket{1, 6, 55}, kDomain, TrackKind::Host, h, 0, 4),
             AssemblerError::stale_ticket, "wrong serial rejected");
    checkErr(assembler->accept(TakeTicket{1, 5, 999}, kDomain, TrackKind::Host, h, 0, 4),
             AssemblerError::stale_ticket, "foreign issuer with same generation/serial rejected");
    checkEq(staging.status().pending, 0, "rejected chunks enqueued nothing");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h, 0, 4).ok, "correct Host accepted");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p, 0, 4).committed,
          "interval completes after rejections");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h, 0, 4),
             AssemblerError::wrong_frame_range, "replayed interval rejected after commit");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h, 8, 4),
             AssemblerError::wrong_frame_range, "skipping the next interval rejected");
    checkEq(staging.status().enqueued, 1, "only the valid interval was ever enqueued");
}

void differentPeriodWhilePendingIsRejected() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 1, 9};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77), h1 = pattern(4, 2, 0x99);
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok, "Programme period 0");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4),
             AssemblerError::wrong_frame_range, "next-period chunk before period 0 completes rejected");
    checkEq(staging.status().pending, 0, "different period enqueued nothing");
    const auto done = assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4);
    check(done.committed, "pending period 0 completes with its own Host");
    StagedBlockView view;
    check(staging.tryDequeue(view) && toVec(view.tracks[1]) == h0,
          "period 0 holds its own Host, not the next period's");
}

void stagingFullDropsPendingAndFailsClosed() {
    MultiTrackStaging staging(1, 2, 2, 8); // Capacity one block.
    const TakeTicket ticket{1, 1, 9};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
    const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok, "period 0 Programme");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed, "period 0 commits");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).ok, "period 1 Programme");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4),
             AssemblerError::staging_full, "complete interval into a full ring fails explicitly");
    check(assembler->status().phase == AssemblerPhase::failed, "staging fault fails the assembler closed");
    check(staging.status().overflowed, "staging recorded the overflow");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4),
             AssemblerError::wrong_state, "no old payload is retried after the fault");
    StagedBlockView view;
    check(staging.tryDequeue(view) && toVec(view.tracks[0]) == p0 && toVec(view.tracks[1]) == h0,
          "only the first block was ever staged");
    check(!staging.tryDequeue(view), "faulted period 1 never appears in staging");
}

void stopDiscardsPartialAndAcksProducerDrainOnly() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 1, 9};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77), p1 = pattern(4, 2, 0x33);
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok, "period 0 Programme");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed, "period 0 commits");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).ok, "partial period 1");

    const auto stopped = assembler->stop();
    check(stopped.ok && !stopped.committed, "stop reports the producer drain ack");
    check(assembler->status().phase == AssemblerPhase::stopped, "assembler stopped");
    check(staging.status().phase == StagingPhase::draining && staging.status().producerQuiesced,
          "staging draining with a real producer ack");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, p1, 4, 4),
             AssemblerError::wrong_state, "accept after stop fails explicitly");
    check(!assembler->stop().ok, "second stop fails explicitly");
    StagedBlockView view;
    check(staging.tryDequeue(view) && toVec(view.tracks[0]) == p0, "committed block still drains");
    check(!staging.tryDequeue(view) && staging.status().phase == StagingPhase::closed,
          "ring closes after the writer drains the last committed block");
}

void abortReturnsFailureAndWriterCompletesTheHandshake() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 1, 9};
    check(staging.start(1, ticket), "staging starts");
    auto assembler = boundAssembler(staging, 2, 4, ticket, programmeHost());

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77), p1 = pattern(4, 2, 0x33);
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok, "period 0 Programme");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed, "period 0 commits");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).ok, "partial period 1");

    const auto aborted = assembler->abort();
    check(!aborted.ok && aborted.error == AssemblerError::abort_pending && !aborted.committed,
          "abort explicitly returns failure: the staging abort is not complete");
    check(assembler->status().phase == AssemblerPhase::aborted, "assembler aborted");
    check(staging.status().phase == StagingPhase::open && staging.status().producerQuiesced,
          "assembler acked the producer only; staging not aborted by it");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, p1, 4, 4),
             AssemblerError::wrong_state, "accept after abort fails explicitly");
    check(!assembler->abort().ok, "second abort fails explicitly");
    // The writer side completes the real handshake now that the
    // producer has quiesced; the partial period 1 was never staged.
    check(staging.requestAbort(ticket, StagingAbortReason::overflow), "writer requests abort");
    check(staging.completeAbort(ticket), "writer completes abort after producer ack");
    check(staging.status().phase == StagingPhase::aborted, "staging aborted by the writer handshake");
    checkEq(staging.status().dropped, 1, "committed-but-undrained block dropped by abort, partial never staged");
    checkEq(staging.status().enqueued, 1, "only period 0 was ever enqueued");
}

void bindRejectsBadRostersDomainsAndTickets() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 1, 9};
    check(staging.start(1, ticket), "staging starts");

    auto unreviewed = programmeHost();
    unreviewed[1].reviewed = false;
    const std::array<TakeTrack, 2> duplicate = {TakeTrack::reviewedTrack(TrackKind::Host),
                                                TakeTrack::reviewedTrack(TrackKind::Host)};
    const std::array<TakeTrack, 2> unknown = {TakeTrack::reviewedTrack(TrackKind::Programme),
                                              TakeTrack{static_cast<TrackKind>(99), true}};
    SameClockStemAssembler assembler(staging, 2, 4);
    check(!assembler.bind(1, ticket, kDomain, unreviewed), "unreviewed track refused");
    check(!assembler.bind(1, ticket, kDomain, programmeHostGuest()), "roster larger than staging refused");
    check(!assembler.bind(1, ticket, kDomain, duplicate), "duplicate kind refused");
    check(!assembler.bind(1, ticket, kDomain, unknown), "unknown kind refused");
    check(!assembler.bind(1, ticket, ClockDomain{0, true}, programmeHost()), "domain id 0 refused");
    check(!assembler.bind(1, ticket, ClockDomain{42, false}, programmeHost()), "untrusted domain refused");
    check(!assembler.bind(1, TakeTicket{1, 2, 9}, kDomain, programmeHost()), "wrong serial refused");
    check(!assembler.bind(1, TakeTicket{1, 1, 8}, kDomain, programmeHost()), "foreign issuer refused");
    check(!assembler.bind(2, ticket, kDomain, programmeHost()), "generation staging has not bound refused");
    check(assembler.status().phase == AssemblerPhase::idle, "failed binds leave the assembler idle");
    check(assembler.bind(1, ticket, kDomain, programmeHost()), "valid bind succeeds after failures");
}

void constructionBoundsThrow() {
    MultiTrackStaging staging(4, 2, 2, 8);
    bool threw = false;
    try {
        SameClockStemAssembler bad(staging, 0, 4);
    } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "zero bytesPerFrame rejected at construction");
    threw = false;
    try {
        SameClockStemAssembler bad(staging, 4, 4);
    } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "bytesPerFrame not matching staging rejected");
    threw = false;
    try {
        SameClockStemAssembler bad(staging, 2, 9);
    } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "period longer than staging block cap rejected");
    threw = false;
    try {
        SameClockStemAssembler bad(staging, 2, 0);
    } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "zero period rejected");
}

} // namespace

int main() {
    try {
        twoTrackOutOfOrderSamePeriodAssemblesOnceInPlanOrder();
        threeTrackOutOfOrderSamePeriodAssemblesOnce();
        duplicateRejectedAndFirstPayloadWins();
        crossDomainUntrustedAndUnknownKindRejectedWithoutMutation();
        skipWrongLengthAndStaleTicketRejected();
        differentPeriodWhilePendingIsRejected();
        stagingFullDropsPendingAndFailsClosed();
        stopDiscardsPartialAndAcksProducerDrainOnly();
        abortReturnsFailureAndWriterCompletesTheHandshake();
        bindRejectsBadRostersDomainsAndTickets();
        constructionBoundsThrow();
        std::cout << "multitrack_assembler: bounded same-clock stem assembly ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
