// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::multitrack_staging. No
// devices, permissions, files, audio or threads: compile
// directly with
//   g++ -std=c++20 -Iapps/native tests/desktop/multitrack_staging_tests.cpp -o multitrack_staging_tests
// Single-threaded and deterministic: the consumer is a fake that
// simply does not dequeue when the bounded/full cases need it.
// Real two-thread concurrency is NOT exercised here.
#include "audio/multitrack_staging.hpp"

#include <cstdint>
#include <iostream>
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

void abortDiscardsPendingAndStaleAbortIsNoop() {
    MultiTrackStaging staging(4, 2, 2, 4);
    const TakeTicket ticket{1, 9};
    check(staging.start(1, ticket), "start");
    const auto p1 = pattern(2, 2, 0x11), h1 = pattern(2, 2, 0x77);
    const auto p2 = pattern(2, 2, 0x33), h2 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 0, noMute) == StagingError::none, "enqueue 1");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 2, noMute) == StagingError::none, "enqueue 2");
    check(!staging.abort(TakeTicket{1, 10}, StagingAbortReason::overflow), "stale ticket cannot abort");
    check(staging.status().phase == StagingPhase::open && staging.status().pending == 2,
          "stale abort changed nothing");
    StagedBlockView view;
    check(staging.tryDequeue(view), "consumer still gets the first block");
    check(staging.abort(ticket, StagingAbortReason::overflow), "current ticket aborts");
    const StagingStatus status = staging.status();
    check(status.phase == StagingPhase::aborted, "aborted phase");
    check(status.abortReason.has_value() && *status.abortReason == StagingAbortReason::overflow,
          "abort reason recorded");
    checkEq(status.dropped, 1, "one pending block discarded, not delivered");
    check(!staging.tryDequeue(view), "aborted ring delivers nothing more");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, noMute) == StagingError::wrong_state,
          "no enqueue after abort");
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

} // namespace

int main() {
    try {
        twoDistinguishableSourcesDequeueInOrder();
        boundedFullIsExplicitOverflowNoOverwrite();
        staleTicketAndLateFrameRejected();
        preStartAndBadShapesRejected();
        stopDrainDeliversQueuedThenCloses();
        abortDiscardsPendingAndStaleAbortIsNoop();
        restartBindsNextGenerationOnly();
        invalidConstructionThrows();
        std::cout << "multitrack_staging: bounded SPSC ring + generation/ticket ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
