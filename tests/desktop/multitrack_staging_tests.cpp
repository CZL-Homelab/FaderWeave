// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::multitrack_staging. No
// devices, permissions, files, audio or threads: compile
// directly with
//   g++ -std=c++20 -Iapps/native tests/desktop/multitrack_staging_tests.cpp -o multitrack_staging_tests
// Deterministic state-machine tests plus one bounded two-thread
// SPSC test (no sleep, finite block count). The consumer is a fake that
// simply does not dequeue when the bounded/full cases need it.
// Real two-thread concurrency is NOT exercised here.
#include "audio/multitrack_staging.hpp"

#include <cstdint>
#include <barrier>
#include <iostream>
#include <thread>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fw;
using namespace fw::multitrack_staging;
using namespace fw::take_authorization;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void checkEq(std::uint64_t got, std::uint64_t want, const char* message) {
    if (got != want) throw std::runtime_error(message);
}

std::vector<std::uint8_t> pattern(std::uint32_t count, std::size_t bytesPerFrame, std::uint8_t seed) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count) * bytesPerFrame);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i & 0xFF));
    return bytes;
}
std::vector<MultiTrackFrame> framesOf(std::initializer_list<const std::vector<std::uint8_t>*> payloads) {
    std::vector<MultiTrackFrame> frames;
    for (const auto* payload : payloads) frames.push_back(MultiTrackFrame{*payload});
    return frames;
}
std::vector<std::uint8_t> toVec(std::span<const std::uint8_t> span) {
    return std::vector<std::uint8_t>(span.begin(), span.end());
}
const std::array<bool, 3> noMute = {false, false, false};

void twoDistinguishableSourcesDequeueInOrder() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{1, 7};
    check(staging.start(1, ticket), "start binds generation 1");
    const auto p1 = pattern(4, 2, 0x11), h1 = pattern(4, 2, 0x77);
    const auto p2 = pattern(4, 2, 0x33), h2 = pattern(4, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 4, 0, noMute) == StagingError::none,
          "enqueue first block");
    const std::array<bool, 3> muteHost = {false, true, false};
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 4, 4, muteHost) == StagingError::none,
          "enqueue second block with host muted snapshot");
    StagedBlockView view;
    check(staging.tryDequeue(view), "dequeue first");
    checkEq(view.generation, 1, "first block generation");
    checkEq(view.firstFrame, 0, "first block frame 0");
    checkEq(view.count, 4, "first block count");
    check(toVec(view.tracks[0]) == p1 && toVec(view.tracks[1]) == h1,
          "first block keeps each source pattern separate");
    check(!view.muted[0] && !view.muted[1], "first block unmuted snapshot");
    check(staging.tryDequeue(view), "dequeue second");
    checkEq(view.firstFrame, 4, "second block frame 4");
    check(toVec(view.tracks[0]) == p2 && toVec(view.tracks[1]) == h2,
          "second block patterns intact");
    check(!view.muted[0] && view.muted[1], "mute snapshot travels with the block");
    check(!staging.tryDequeue(view), "ring empty after two dequeues");
    checkEq(staging.status().dequeued, 2, "two blocks dequeued");
}

void boundedFullIsExplicitOverflowNoOverwrite() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    const auto p1 = pattern(2, 2, 0x11), h1 = pattern(2, 2, 0x77);
    const auto p2 = pattern(2, 2, 0x33), h2 = pattern(2, 2, 0x99);
    const auto p3 = pattern(2, 2, 0x55), h3 = pattern(2, 2, 0xAB);
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 0, noMute) == StagingError::none, "fill 1");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 2, noMute) == StagingError::none, "fill 2");
    // Consumer deliberately does not dequeue: the ring is full.
    check(staging.tryEnqueue(ticket, framesOf({&p3, &h3}), 2, 4, noMute) == StagingError::full,
          "third block refused as full");
    check(staging.status().overflowed && staging.status().overflowCount == 1,
          "overflow is recorded, not silent");
    checkEq(staging.status().pending, 2, "full ring still holds two blocks");
    checkEq(staging.status().nextFrame, 4, "rejected block advanced no frame counter");
    StagedBlockView view;
    check(staging.tryDequeue(view) && toVec(view.tracks[0]) == p1 && toVec(view.tracks[1]) == h1,
          "oldest block not overwritten");
    check(staging.tryDequeue(view) && toVec(view.tracks[0]) == p2 && toVec(view.tracks[1]) == h2,
          "second block not overwritten");
    check(staging.tryEnqueue(ticket, framesOf({&p3, &h3}), 2, 4, noMute) == StagingError::none,
          "enqueue succeeds again after a dequeue");
}

void staleTicketAndLateFrameRejected() {
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket{2, 5};
    check(staging.start(2, ticket), "start generation 2");
    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);
    check(staging.tryEnqueue(TakeTicket{2, 6}, framesOf({&p, &h}), 4, 0, noMute) == StagingError::stale_ticket,
          "wrong serial refused");
    check(staging.tryEnqueue(TakeTicket{1, 5}, framesOf({&p, &h}), 4, 0, noMute) == StagingError::stale_ticket,
          "previous generation ticket refused");
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 4, 4, noMute) == StagingError::bad_block,
          "gap in firstFrame refused");
    checkEq(staging.status().pending, 0, "rejected blocks queued nothing");
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 4, 0, noMute) == StagingError::none,
          "correct ticket and frame accepted");
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 4, 0, noMute) == StagingError::bad_block,
          "duplicate firstFrame refused");
}

void preStartAndBadShapesRejected() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    StagedBlockView view;
    check(!staging.tryDequeue(view), "dequeue before start is empty");
    check(staging.tryEnqueue(TakeTicket{1, 1}, framesOf({&p, &h}), 2, 0, noMute) == StagingError::wrong_state,
          "enqueue before start refused");
    check(!staging.start(2, TakeTicket{1, 1}), "ticket generation must match start generation");
    check(staging.start(1, TakeTicket{1, 1}), "start");
    check(staging.tryEnqueue(TakeTicket{1, 1}, framesOf({&p}), 2, 0, noMute) == StagingError::bad_block,
          "wrong track count refused");
    check(staging.tryEnqueue(TakeTicket{1, 1}, framesOf({&p, &h}), 0, 0, noMute) == StagingError::bad_block,
          "zero count refused");
    const auto shortPayload = pattern(2, 1, 0x11);
    check(staging.tryEnqueue(TakeTicket{1, 1}, framesOf({&shortPayload, &h}), 2, 0, noMute) == StagingError::bad_block,
          "short payload refused");
    checkEq(staging.status().pending, 0, "bad shapes queued nothing");
}

void stopDrainDeliversQueuedThenCloses() {
    MultiTrackStaging staging(4, 2, 2, 4);
    const TakeTicket ticket{1, 3};
    check(staging.start(1, ticket), "start");
    const auto p1 = pattern(2, 2, 0x11), h1 = pattern(2, 2, 0x77);
    const auto p2 = pattern(2, 2, 0x33), h2 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 0, noMute) == StagingError::none, "enqueue 1");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 2, noMute) == StagingError::none, "enqueue 2");
    check(staging.stopDrain(), "stopDrain from open");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 4, noMute) == StagingError::wrong_state,
          "no new blocks after stopDrain");
    StagedBlockView view;
    check(staging.tryDequeue(view) && toVec(view.tracks[0]) == p1, "drain delivers first block");
    check(staging.status().phase == StagingPhase::draining, "still draining with one block left");
    check(staging.tryDequeue(view) && toVec(view.tracks[0]) == p2, "drain delivers second block");
    check(staging.status().phase == StagingPhase::closed, "ring closes once drained");
    check(!staging.tryDequeue(view), "closed ring stays empty");
}

void abortDiscardsPendingOnlyAfterProducerQuiesce() {
    MultiTrackStaging staging(4, 2, 2, 4);
    const TakeTicket ticket{1, 9};
    check(staging.start(1, ticket), "start");
    const auto p1 = pattern(2, 2, 0x11), h1 = pattern(2, 2, 0x77);
    const auto p2 = pattern(2, 2, 0x33), h2 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 0, noMute) == StagingError::none, "enqueue 1");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 2, noMute) == StagingError::none, "enqueue 2");
    check(!staging.requestAbort(TakeTicket{1, 10}, StagingAbortReason::overflow), "stale ticket cannot request abort");
    check(staging.status().phase == StagingPhase::open && staging.status().pending == 2,
          "stale abort request changed nothing");
    check(staging.requestAbort(ticket, StagingAbortReason::overflow), "current ticket requests abort");
    // Not yet quiesced: completion must refuse and deliver nothing.
    check(!staging.completeAbort(ticket), "completeAbort refused before producer quiesce");
    StagedBlockView view;
    check(!staging.tryDequeue(view), "no delivery while abort is requested");
    checkEq(staging.status().pending, 2, "pending blocks kept until the ack");
    staging.producerStop();
    check(staging.completeAbort(ticket), "completeAbort succeeds after quiesce");
    const StagingStatus status = staging.status();
    check(status.phase == StagingPhase::aborted, "aborted phase");
    check(status.abortReason.has_value() && *status.abortReason == StagingAbortReason::overflow,
          "abort reason recorded");
    checkEq(status.dropped, 2, "all pending blocks discarded, not delivered");
    check(!staging.tryDequeue(view), "aborted ring delivers nothing");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 0, noMute) == StagingError::wrong_state,
          "no enqueue after abort");
}

void convenienceAbortRequiresQuiescedProducer() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    check(!staging.abort(ticket, StagingAbortReason::interrupted),
          "convenience abort cannot complete against a live producer");
    check(staging.status().phase == StagingPhase::aborting,
          "request was accepted (aborting); completion waits for the ack");
    staging.producerStop();
    check(staging.completeAbort(ticket), "completion succeeds after producerStop");
    check(staging.status().phase == StagingPhase::aborted, "aborted via request/ack");
}

void capacityOneViewSurvivesProducerOverwrite() {
    // The view must be stable after the producer overwrites the
    // ring slot: dequeue copies to consumer scratch before
    // releasing tail_. Capacity 1 makes the overwrite immediate.
    MultiTrackStaging staging(1, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    const auto p1 = pattern(2, 2, 0x11), h1 = pattern(2, 2, 0x77);
    const auto p2 = pattern(2, 2, 0x33), h2 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 0, noMute) == StagingError::none, "enqueue 1");
    StagedBlockView view;
    check(staging.tryDequeue(view), "dequeue 1");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 2, noMute) == StagingError::none,
          "producer overwrites the single ring slot");
    check(toVec(view.tracks[0]) == p1 && toVec(view.tracks[1]) == h1,
          "view still holds the first block after the overwrite");
    checkEq(view.firstFrame, 0, "view metadata unchanged by the overwrite");
    check(staging.tryDequeue(view), "dequeue 2");
    check(toVec(view.tracks[0]) == p2 && toVec(view.tracks[1]) == h2, "second block intact");
}

void restartBindsNextGenerationOnly() {
    MultiTrackStaging staging(2, 2, 2, 4);
    check(staging.start(1, TakeTicket{1, 1}), "start generation 1");
    check(staging.stopDrain(), "drain generation 1");
    check(staging.status().phase == StagingPhase::closed, "closed after empty drain");
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    check(staging.start(2, TakeTicket{2, 4}), "restart binds generation 2");
    check(staging.tryEnqueue(TakeTicket{1, 1}, framesOf({&p, &h}), 2, 0, noMute) == StagingError::stale_ticket,
          "previous generation ticket refused in new take");
    check(staging.tryEnqueue(TakeTicket{2, 4}, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none,
          "frame counter resets to 0 for the new take");
}

void twoThreadSpscDeliversInOrder(std::size_t capacity) {
    constexpr int kBlocks = 200;
    constexpr std::uint32_t kCount = 2;
    MultiTrackStaging staging(capacity, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start threaded staging");
    std::atomic<bool> ok{true};
    std::thread producer([&] {
        for (int i = 0; i < kBlocks; ++i) {
            const auto p = pattern(kCount, 2, static_cast<std::uint8_t>(0x10 + i));
            const auto h = pattern(kCount, 2, static_cast<std::uint8_t>(0x80 + i));
            // Retry only on full; the consumer always drains, so
            // this terminates without any sleep or timeout.
            while (staging.tryEnqueue(ticket, framesOf({&p, &h}), kCount,
                                      static_cast<std::uint32_t>(i * kCount), noMute) ==
                   StagingError::full)
                std::this_thread::yield();
            if (staging.status().phase != StagingPhase::open && staging.status().phase != StagingPhase::draining)
                ok = false;
        }
        staging.stopDrain();
    });
    std::thread consumer([&] {
        StagedBlockView view;
        for (int i = 0; i < kBlocks; ++i) {
            while (!staging.tryDequeue(view)) std::this_thread::yield();
            const auto wantP = pattern(kCount, 2, static_cast<std::uint8_t>(0x10 + i));
            const auto wantH = pattern(kCount, 2, static_cast<std::uint8_t>(0x80 + i));
            if (view.generation != 1 || view.firstFrame != static_cast<std::uint32_t>(i * kCount) ||
                view.count != kCount || toVec(view.tracks[0]) != wantP ||
                toVec(view.tracks[1]) != wantH)
                ok = false;
        }
    });
    producer.join();
    consumer.join();
    check(ok.load(), "two-thread SPSC delivered every block in order, patterns intact");
    checkEq(staging.status().enqueued, kBlocks, "threaded enqueued count");
    checkEq(staging.status().dequeued, kBlocks, "threaded dequeued count");
    check(staging.status().phase == StagingPhase::closed, "threaded drain closed the ring");
}

void ackPermanentlyEndsAcceptance() {
    // producerStop() is an ack: even with the phase still open,
    // tryEnqueue must refuse forever after it.
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none, "enqueue before ack");
    staging.producerStop();
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 2, noMute) == StagingError::wrong_state,
          "no acceptance after producerStop ack");
    checkEq(staging.status().pending, 1, "acked enqueue wrote nothing");
    check(staging.status().producerQuiesced, "quiesce visible in status");
    // stopDrain() is also an ack.
    MultiTrackStaging second(2, 2, 2, 4);
    check(second.start(1, ticket), "start second");
    check(second.stopDrain(), "stopDrain");
    check(second.tryEnqueue(ticket, framesOf({&p, &h}), 2, 0, noMute) == StagingError::wrong_state,
          "no acceptance after stopDrain ack");
    check(second.status().producerQuiesced, "stopDrain sets the ack");
    // start() resets the ack for the next generation.
    check(second.start(2, TakeTicket{2, 1}), "reopen generation 2");
    check(second.tryEnqueue(TakeTicket{2, 1}, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none,
          "acceptance resumes only after start resets the ack");
}

void beginDrainDoesNotAcknowledgeProducerQuiescence() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none,
          "enqueue before consumer drain");
    check(staging.beginDrain(), "beginDrain from open");
    check(staging.status().phase == StagingPhase::draining, "beginDrain enters draining");
    check(!staging.status().producerQuiesced, "beginDrain never acknowledges producer quiescence");
    StagedBlockView view;
    check(staging.tryDequeue(view), "dequeue the queued block while draining");
    check(staging.status().phase == StagingPhase::draining, "drained but unacknowledged ring stays draining");
    check(!staging.tryDequeue(view) && staging.status().phase == StagingPhase::draining,
          "empty consumer cannot close before producer quiescence");
    check(!staging.status().producerQuiesced, "consumer drain left producer ack owed");
    check(staging.tryEnqueue(TakeTicket{ticket.generation, ticket.serial + 1},
                             framesOf({&p, &h}), 2, 2, noMute) == StagingError::wrong_state &&
              !staging.status().producerQuiesced,
          "a stale ticket cannot acknowledge the bound producer's drain");
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 2, noMute) == StagingError::wrong_state,
          "producer sees drain request and refuses the next block");
    check(staging.status().producerQuiesced, "producer refusal acknowledges the drain");
    check(!staging.tryDequeue(view) && staging.status().phase == StagingPhase::closed,
          "consumer closes only after observing producer ack and empty ring");
    check(staging.beginDrain(), "beginDrain is true on closed");

    MultiTrackStaging aborting(2, 2, 2, 4);
    const TakeTicket t2{1, 2};
    check(aborting.start(1, t2), "start aborting");
    check(aborting.requestAbort(t2, StagingAbortReason::overflow), "request abort");
    check(!aborting.beginDrain(), "beginDrain refuses while aborting");
    check(!aborting.status().producerQuiesced, "refused beginDrain leaves producer ack owed");
    aborting.producerStop();
    check(aborting.completeAbort(t2), "real producer ack completes abort");
}

void abortReasonIsFrozenAtFirstSuccessAndTakeScoped() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    check(!staging.status().abortReason.has_value(), "no reason before any request");
    check(staging.requestAbort(ticket, StagingAbortReason::overflow), "request overflow");
    check(staging.status().abortReason.has_value() &&
              *staging.status().abortReason == StagingAbortReason::overflow,
          "reason visible once the request is released");
    // A stale-ticket request must not rewrite the pending reason.
    check(!staging.requestAbort(TakeTicket{1, 2}, StagingAbortReason::interrupted),
          "stale ticket cannot request abort");
    check(*staging.status().abortReason == StagingAbortReason::overflow,
          "stale request leaves the pending reason untouched");
    // A repeat with the current ticket is idempotent, but the
    // first successful reason is frozen: it must not be replaced.
    check(staging.requestAbort(ticket, StagingAbortReason::interrupted),
          "repeat request is idempotent");
    check(*staging.status().abortReason == StagingAbortReason::overflow,
          "first successful reason stays frozen under a repeat");
    staging.producerStop();
    check(staging.completeAbort(ticket), "complete abort");
    check(staging.start(2, TakeTicket{2, 1}), "reopen");
    check(!staging.status().abortReason.has_value(), "reason does not leak into the next take");
}

void terminalSameTicketRequestAbortPreservesSealedReason() {
    // After completeAbort the phase is terminal. A later request
    // with the same (still bound) ticket must fail and must not
    // rewrite the sealed reason -- including via abort(), whose
    // request phase is the same entry point.
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none, "enqueue");
    check(staging.requestAbort(ticket, StagingAbortReason::overflow), "first abort request");
    staging.producerStop();
    check(staging.completeAbort(ticket), "abort seals to aborted");
    const StagingStatus sealed = staging.status();
    check(sealed.phase == StagingPhase::aborted && sealed.abortReason.has_value() &&
              *sealed.abortReason == StagingAbortReason::overflow && sealed.dropped == 1,
          "sealed aborted state with overflow reason");
    check(!staging.requestAbort(ticket, StagingAbortReason::interrupted),
          "same-ticket request after aborted is rejected");
    check(!staging.abort(ticket, StagingAbortReason::interrupted),
          "convenience abort after aborted is rejected");
    const StagingStatus after = staging.status();
    check(after.phase == StagingPhase::aborted && after.abortReason.has_value() &&
              *after.abortReason == StagingAbortReason::overflow && after.dropped == 1,
          "sealed reason and accounting survive same-ticket retries");
    // The old ticket stays stale once a newer generation starts.
    check(staging.start(2, TakeTicket{2, 1}), "reopen generation 2");
    check(!staging.requestAbort(ticket, StagingAbortReason::interrupted),
          "old-generation ticket cannot abort the new take");
    check(!staging.status().abortReason.has_value(), "new take has no reason");

    // A closed take likewise rejects a same-ticket abort and
    // reports no reason at all.
    MultiTrackStaging closed(2, 2, 2, 4);
    const TakeTicket closedTicket{1, 9};
    check(closed.start(1, closedTicket), "closed staging start");
    check(closed.tryEnqueue(closedTicket, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none,
          "closed staging enqueue");
    check(closed.stopDrain(), "stopDrain");
    StagedBlockView view;
    check(closed.tryDequeue(view), "drain the only block");
    check(closed.status().phase == StagingPhase::closed, "drained ring is closed");
    check(!closed.requestAbort(closedTicket, StagingAbortReason::overflow),
          "same-ticket request after closed is rejected");
    check(!closed.status().abortReason.has_value() && !closed.status().abortRequested,
          "closed take reports no abort reason");
}

void twoThreadAbortInterleavingDiscardsSafely() {
    // Producer retries on full while the consumer aborts after
    // 10 blocks. Bounded by the abort handshake, no sleep.
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start threaded abort");
    std::atomic<bool> ok{true};
    std::thread producer([&] {
        for (std::uint32_t i = 0;; ++i) {
            const auto p = pattern(2, 2, static_cast<std::uint8_t>(0x10 + i));
            const auto h = pattern(2, 2, static_cast<std::uint8_t>(0x80 + i));
            const StagingError error =
                staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, i * 2, noMute);
            if (error == StagingError::full) {
                std::this_thread::yield();
                --i; // Retry the same block; frame counter did not move.
                continue;
            }
            if (error != StagingError::none) break; // Ack/refusal ends acceptance.
        }
    });
    std::thread consumer([&] {
        StagedBlockView view;
        std::uint32_t received = 0;
        while (received < 10) {
            // Concurrent status reads must be safe; values may be
            // transient, so only exercise them here.
            (void)staging.status();
            if (staging.tryDequeue(view)) {
                const auto wantP = pattern(2, 2, static_cast<std::uint8_t>(0x10 + received));
                if (view.firstFrame != received * 2 || toVec(view.tracks[0]) != wantP) ok = false;
                ++received;
            } else {
                std::this_thread::yield();
            }
        }
        check(staging.requestAbort(ticket, StagingAbortReason::overflow), "consumer requests abort");
        // Wait only for the producer's ack; bounded by the
        // producer's refusal of its next enqueue, not by time.
        while (!staging.completeAbort(ticket)) std::this_thread::yield();
    });
    producer.join();
    consumer.join();
    check(ok.load(), "blocks received before abort were intact and in order");
    const StagingStatus status = staging.status();
    check(status.phase == StagingPhase::aborted, "threaded abort completed, not closed");
    checkEq(status.dequeued + status.dropped, status.enqueued,
          "every published block was either delivered or discarded");
    check(status.abortReason.has_value() && *status.abortReason == StagingAbortReason::overflow,
          "threaded abort reason recorded");
}

void acceptedAbortIsNotOverwrittenByStopDrain() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket{1, 1};
    check(staging.start(1, ticket), "start");
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none, "enqueue");
    check(staging.requestAbort(ticket, StagingAbortReason::overflow), "abort accepted");
    check(staging.status().phase == StagingPhase::aborting, "phase is aborting");
    check(staging.stopDrain(), "stopDrain still acks");
    check(staging.status().phase == StagingPhase::aborting,
          "stopDrain must not replace aborting with draining/closed");
    check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 2, noMute) == StagingError::wrong_state,
          "no acceptance while aborting");
    staging.producerStop();
    check(staging.completeAbort(ticket), "complete abort after ack");
    check(staging.status().phase == StagingPhase::aborted, "aborted is terminal");
    check(staging.stopDrain() == false, "stopDrain after abort does not revive the take");
    check(staging.status().phase == StagingPhase::aborted, "aborted survives a late stopDrain");
}

void startRejectsSameOrOlderGeneration() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    check(staging.start(1, TakeTicket{1, 1}), "start generation 1");
    check(staging.stopDrain(), "close generation 1");
    check(staging.status().phase == StagingPhase::closed, "closed");
    check(!staging.start(1, TakeTicket{1, 1}), "same generation/ticket replay refused");
    check(staging.status().phase == StagingPhase::closed &&
              staging.status().generation == 1,
          "refused replay changed no state");
    check(!staging.start(0, TakeTicket{}), "zero generation refused");
    check(staging.start(2, TakeTicket{2, 7}), "next generation accepted");
    check(staging.tryEnqueue(TakeTicket{1, 1}, framesOf({&p, &h}), 2, 0, noMute) ==
              StagingError::stale_ticket,
          "old ticket is stale in the new generation");
    check(staging.tryEnqueue(TakeTicket{2, 7}, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none,
          "new ticket accepted");
    check(!staging.start(1, TakeTicket{1, 1}), "rollback refused while running");
    check(staging.status().phase == StagingPhase::open, "rollback attempt changed no state");
}

void stopDrainVsRequestAbortBarrier(bool prefill) {
    // Both sides released by one barrier: whichever CAS wins,
    // the terminal phase must be exactly one of closed/aborted
    // and the accounting must balance. Bounded iterations.
    for (int iteration = 0; iteration < 20; ++iteration) {
        MultiTrackStaging staging(2, 2, 2, 4);
        const TakeTicket ticket{1, 1};
        check(staging.start(1, ticket), "barrier test start");
        const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
        if (prefill)
            check(staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none,
                  "prefill one block");
        std::barrier sync{2};
        std::thread producer([&] {
            sync.arrive_and_wait();
            staging.stopDrain();
        });
        std::thread consumer([&] {
            sync.arrive_and_wait();
            staging.requestAbort(ticket, StagingAbortReason::interrupted);
            for (int attempt = 0; attempt < 10000 && !staging.completeAbort(ticket); ++attempt)
                std::this_thread::yield();
        });
        producer.join();
        consumer.join();
        const StagingStatus status = staging.status();
        check(status.phase == StagingPhase::aborted || status.phase == StagingPhase::closed,
              "barrier race ends in exactly one terminal phase");
        checkEq(status.dequeued + status.dropped, status.enqueued,
              "barrier race accounting balances");
        check(status.pending <= staging.capacityBlocks(), "pending never exceeds capacity");
    }
}

void invalidConstructionThrows() {
    bool threw = false;
    try {
        MultiTrackStaging bad(0, 2, 2, 4);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "zero capacity rejected at construction");
    threw = false;
    try {
        MultiTrackStaging bad(2, 4, 2, 4);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "track count above the multi-track cap rejected");
}

void foreignIssuerWithSameGenerationAndSerialRejected() {
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket own{1, 1, 111};
    const TakeTicket foreign{1, 1, 222};
    const std::vector<std::uint8_t> p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    const std::array<bool, 2> noMute{false, false};
    check(staging.start(1, own), "start binds issuer 111");
    check(staging.status().boundIssuer == 111, "status reports bound issuer");
    check(staging.tryEnqueue(foreign, framesOf({&p, &h}), 2, 0, noMute) == StagingError::stale_ticket,
          "foreign issuer with same generation/serial rejected");
    check(staging.tryEnqueue(own, framesOf({&p, &h}), 2, 0, noMute) == StagingError::none,
          "own issuer enqueues");
    StagedBlockView view;
    check(staging.tryDequeue(view), "dequeue own block");
    check(view.issuer == 111, "view carries the bound issuer");
    check(!staging.requestAbort(foreign, StagingAbortReason::overflow),
          "foreign issuer cannot request abort");
    check(!staging.abort(foreign, StagingAbortReason::interrupted),
          "foreign issuer cannot abort");
    check(staging.status().phase == StagingPhase::open, "foreign abort left staging open");
}

} // namespace

int main() {
    try {
        twoDistinguishableSourcesDequeueInOrder();
        boundedFullIsExplicitOverflowNoOverwrite();
        staleTicketAndLateFrameRejected();
        preStartAndBadShapesRejected();
        stopDrainDeliversQueuedThenCloses();
        abortDiscardsPendingOnlyAfterProducerQuiesce();
        convenienceAbortRequiresQuiescedProducer();
        capacityOneViewSurvivesProducerOverwrite();
        twoThreadSpscDeliversInOrder(1);
        twoThreadSpscDeliversInOrder(2);
        ackPermanentlyEndsAcceptance();
        beginDrainDoesNotAcknowledgeProducerQuiescence();
        abortReasonIsFrozenAtFirstSuccessAndTakeScoped();
        terminalSameTicketRequestAbortPreservesSealedReason();
        twoThreadAbortInterleavingDiscardsSafely();
        acceptedAbortIsNotOverwrittenByStopDrain();
        startRejectsSameOrOlderGeneration();
        stopDrainVsRequestAbortBarrier(false);
        stopDrainVsRequestAbortBarrier(true);
        restartBindsNextGenerationOnly();
        invalidConstructionThrows();
        foreignIssuerWithSameGenerationAndSerialRejected();
        std::cout << "multitrack_staging: bounded SPSC ring + generation/ticket ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
