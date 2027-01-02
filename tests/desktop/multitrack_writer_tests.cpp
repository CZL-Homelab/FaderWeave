// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::multitrack_writer. No devices,
// permissions, files or production audio: compile directly with
//   g++ -std=c++20 -pthread -Iapps/native tests/desktop/multitrack_writer_tests.cpp apps/native/audio/multitrack.cpp -o multitrack_writer_tests
// In-memory sinks only. The adapter is R&D and unlinked from any
// host; these tests exercise its staging <-> coordinator glue.
#include "audio/multitrack_writer.hpp"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

// Synthetic allocation probe for the writer hot path. No
// production hook is added: the test replaces global operator
// new to count allocations and, while failNext is armed, to
// throw std::bad_alloc on the next allocation. An old
// activeTicketError() copying the armed plan / bound destination
// through coordinator.status() would throw inside a noexcept
// function and terminate; the non-allocating queries must not.
namespace {
struct AllocationProbe {
    std::size_t calls = 0;
    bool failNext = false;
};
AllocationProbe g_allocationProbe;
} // namespace

void* operator new(std::size_t size) {
    ++g_allocationProbe.calls;
    if (g_allocationProbe.failNext) {
        g_allocationProbe.failNext = false;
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

using namespace fw;
using namespace fw::multitrack_staging;
using namespace fw::multitrack_take;
using namespace fw::multitrack_writer;
using namespace fw::take_authorization;

static_assert(!std::is_copy_constructible_v<StagingWriterAdapter>,
              "writer adapter must not be copy-constructible");
static_assert(!std::is_move_constructible_v<StagingWriterAdapter>,
              "writer adapter must not be move-constructible");
static_assert(noexcept(std::declval<const MultiTrackTakeCoordinator&>().phase()),
              "coordinator phase() must be noexcept");
static_assert(noexcept(std::declval<const MultiTrackTakeCoordinator&>().currentTicket()),
              "coordinator currentTicket() must be noexcept");
static_assert(noexcept(std::declval<const MultiTrackTakeCoordinator&>().currentPlanGeneration()),
              "coordinator currentPlanGeneration() must be noexcept");
static_assert(noexcept(std::declval<const TakeAuthorization&>().currentPlanGeneration()),
              "gate currentPlanGeneration() must be noexcept");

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
    std::size_t calls = 0;
    bool failSeal = false;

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

std::vector<std::uint8_t> pattern(std::uint32_t count, std::size_t bytesPerFrame, std::uint8_t seed) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count) * bytesPerFrame);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i & 0xFF));
    return bytes;
}
bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t byte) { return byte == 0; });
}
std::vector<MultiTrackFrame> framesOf(std::initializer_list<const std::vector<std::uint8_t>*> payloads) {
    std::vector<MultiTrackFrame> frames;
    for (const auto* payload : payloads) frames.push_back(MultiTrackFrame{*payload});
    return frames;
}

std::vector<SinkBinding> bindings(std::initializer_list<SinkBinding> list) {
    return std::vector<SinkBinding>(list.begin(), list.end());
}

std::array<TakeTrack, 2> programmeHost() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host)};
}

// Arm, bind two in-memory sinks and begin the coordinator, then
// start the staging on the issued ticket. The caller owns all
// objects; this only wires them in the reviewed order.
TakeTicket runningTake(MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
                       RecordingSink& programme, RecordingSink& host, const char* destination) {
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, programmeHost(), destination, 1}).ok,
          "arm programme+host");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                          SinkBinding{TrackKind::Host, &host}}),
                         destination, 1).ok, "bind sinks in plan order");
    const auto [beginResult, ticketOpt] = take.begin(1);
    check(beginResult.ok && ticketOpt.has_value(), "begin issues the ticket");
    check(staging.start(1, *ticketOpt), "staging starts on the issued ticket");
    return *ticketOpt;
}

// An empty ring is not a producer acknowledgement: the producer may
// still be between its final phase check and publication. Hold the
// real producer at a deterministic barrier after an accepted block
// and before its explicit stop, then let the consumer drain the ring.
void drainWaitsForGenuineProducerQuiescence() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(2, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-quiesce");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind quiesce fixture");
    const auto p = pattern(2, 2, 0x11), h = pattern(2, 2, 0x77);
    const std::array<bool, 2> unmuted{false, false};
    std::barrier rendezvous(2);
    StagingError accepted = StagingError::wrong_state;
    std::thread producer([&] {
        accepted = staging.tryEnqueue(ticket, framesOf({&p, &h}), 2, 0, unmuted);
        rendezvous.arrive_and_wait();
        rendezvous.arrive_and_wait();
        staging.producerStop();
    });
    rendezvous.arrive_and_wait();
    const WriterResult premature = adapter.drainAndFinish();
    const StagingStatus beforeAck = staging.status();
    const auto takeBeforeAck = take.status();
    const bool noSealBeforeAck = programme.seals.empty() && host.seals.empty();
    rendezvous.arrive_and_wait();
    producer.join();
    check(accepted == StagingError::none, "producer accepted its block");
    check(!premature.ok && premature.error == WriterError::wrong_state,
          "writer cannot finish merely because the ring looks empty");
    check(beforeAck.phase == StagingPhase::draining && beforeAck.pending == 0 &&
              !beforeAck.producerQuiesced && takeBeforeAck.phase == CoordinatorPhase::running &&
              noSealBeforeAck, "before genuine ack, drain stays open and does not seal");
    check(adapter.drainAndFinish().ok, "retry after producer ack completes");
    check(staging.status().phase == StagingPhase::closed && staging.status().pending == 0 &&
              take.status().phase == CoordinatorPhase::complete && take.status().committedFrames == 2,
          "accepted block committed exactly once before successful finish");
    check(programme.appends.size() == 1 && host.appends.size() == 1 &&
              programme.appends[0].bytes == p && host.appends[0].bytes == h &&
              programme.seals.size() == 1 && host.seals.size() == 1 &&
              programme.seals[0] == 2 && host.seals[0] == 2,
          "both actual synthetic sources preserved and sealed once");
}

void happyPathOrderFrozenMuteThenDrainFinish() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 4);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-1");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "adapter binds the running ticket");
    check(adapter.phase() == WriterPhase::bound && adapter.ticket() == ticket, "adapter bound");

    const std::array<bool, 2> unmuted{false, false};
    const std::array<bool, 2> hostMuted{false, true};
    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
    const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
    const auto p2 = pattern(4, 2, 0x55), h2 = pattern(4, 2, 0xAB);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 4, 0, unmuted) == StagingError::none, "enqueue block 0");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 4, 4, hostMuted) == StagingError::none,
          "enqueue block 1 with host muted in its snapshot");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 4, 8, unmuted) == StagingError::none, "enqueue block 2");

    const WriterResult first = adapter.pumpOnce();
    check(first.ok && first.hadBlock, "pump first block");
    const WriterResult second = adapter.pumpOnce();
    check(second.ok && second.hadBlock, "pump second block");
    check(programme.appends.size() == 2 && programme.appends[0].bytes == p0 && programme.appends[1].bytes == p1,
          "programme receives its own patterns in order");
    check(host.appends.size() == 2 && host.appends[0].bytes == h0 &&
              host.appends[1].bytes.size() == h1.size() && allZero(host.appends[1].bytes),
          "frozen mute zeroes the host track for exactly the muted block");
    check(adapter.pumpOnce().ok && !adapter.pumpOnce().hadBlock, "empty ring is a successful no-block pump");

    staging.producerStop();
    const WriterResult done = adapter.drainAndFinish();
    check(done.ok, "drainAndFinish pushes the last block then finishes");
    check(programme.appends.size() == 3 && programme.appends[2].bytes == p2 &&
              host.appends.size() == 3 && host.appends[2].bytes == h2,
          "mute snapshot does not leak past its block");
    check(programme.appends[2].firstFrame == 8 && host.appends[2].firstFrame == 8, "common frame order preserved");
    check(adapter.phase() == WriterPhase::finished && take.status().phase == CoordinatorPhase::complete,
          "finished only after the ring closed and the coordinator completed");
    check(programme.seals.size() == 1 && programme.seals[0] == 12 && host.seals.size() == 1 && host.seals[0] == 12,
          "each sink sealed exactly once to 12");
    check(!adapter.pumpOnce().ok && !adapter.drainAndFinish().ok, "no work after finish");
}

void drainAndFinishDrainsQueuedWithoutPriorPump() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 4);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-2");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    const auto p1 = pattern(2, 2, 0x33), h1 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue 0");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::none, "enqueue 1");
    staging.producerStop();
    check(adapter.drainAndFinish().ok, "drainAndFinish drains the queue itself");
    check(programme.appends.size() == 2 && host.appends.size() == 2 &&
              programme.appends[0].bytes == p0 && host.appends[1].bytes == h1,
          "queued blocks pushed in ring order");
    check(take.status().phase == CoordinatorPhase::complete && take.status().committedFrames == 4,
          "complete to 4 frames");
}

void bindRejectsWrongTicketAndGeometry() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 4);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-3");
    StagingWriterAdapter adapter(staging, take);
    check(!adapter.bind(TakeTicket{ticket.generation, ticket.serial + 1}), "wrong serial refused");
    check(!adapter.bind(TakeTicket{999, ticket.serial}), "wrong generation refused");
    check(adapter.phase() == WriterPhase::idle, "refused binds stay idle");
    check(programme.appends.empty() && host.seals.empty(), "refused binds touch no sink");
    check(adapter.bind(ticket), "correct ticket binds after refusals");

    // Geometry mismatch: staging bytesPerFrame differs from the coordinator.
    RecordingSink p2, h2;
    MultiTrackTakeCoordinator take2(2);
    MultiTrackStaging narrow(4, 2, 1, 4);
    const TakeTicket ticket2 = runningTake(take2, narrow, p2, h2, "writer-4");
    StagingWriterAdapter bad(narrow, take2);
    check(!bad.bind(ticket2), "bytesPerFrame mismatch refused");

    // Generation mismatch: staging started on a different generation.
    RecordingSink p3, h3;
    MultiTrackTakeCoordinator take3(2);
    MultiTrackStaging staging3(4, 2, 2, 4);
    check(take3.arm(ArmRequest{TakeSource::LocalForeground, true, programmeHost(), "writer-5", 1}).ok, "arm third");
    check(take3.bindSinks(bindings({SinkBinding{TrackKind::Programme, &p3}, SinkBinding{TrackKind::Host, &h3}}),
                         "writer-5", 1).ok, "bind third");
    const auto [beginResult, ticketOpt] = take3.begin(1);
    check(beginResult.ok && ticketOpt.has_value(), "begin third");
    check(staging3.start(2, TakeTicket{2, 1}), "staging started on generation 2");
    StagingWriterAdapter wrongGen(staging3, take3);
    check(!wrongGen.bind(*ticketOpt), "generation mismatch refused");

    // Same generation but a different bound ticket serial: staging and
    // coordinator must agree on the exact issued ticket before binding.
    RecordingSink p4, h4;
    MultiTrackTakeCoordinator take4(2);
    MultiTrackStaging staging4(4, 2, 2, 4);
    check(take4.arm(ArmRequest{TakeSource::LocalForeground, true, programmeHost(), "writer-6", 1}).ok,
          "arm fourth");
    check(take4.bindSinks(bindings({SinkBinding{TrackKind::Programme, &p4}, SinkBinding{TrackKind::Host, &h4}}),
                          "writer-6", 1).ok, "bind fourth");
    const auto [begin4, ticket4] = take4.begin(1);
    check(begin4.ok && ticket4.has_value(), "begin fourth");
    check(staging4.start(1, TakeTicket{1, ticket4->serial + 1}), "staging started on wrong serial");
    StagingWriterAdapter wrongSerial(staging4, take4);
    check(!wrongSerial.bind(*ticket4), "bound ticket serial mismatch refused");
    check(wrongSerial.phase() == WriterPhase::idle, "serial mismatch leaves adapter idle");
    check(p4.appends.empty() && h4.seals.empty(), "serial mismatch touches no sink");
}

void producerQueueIsDecoupledFromBlockedWriter() {
    // A fake blocked writer simply does not dequeue: the producer
    // must still enqueue into the bounded ring without waiting on
    // any sink, and the blocks must arrive later, intact.
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(2, 2, 2, 4);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-6");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    const auto p1 = pattern(2, 2, 0x33), h1 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "producer fills slot 0");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::none, "producer fills slot 1");
    checkEq(staging.status().pending, 2, "bounded ring holds both blocks while the writer is blocked");
    check(programme.appends.empty() && host.appends.empty(), "no sink writes before the writer pumps");
    check(adapter.pumpOnce().hadBlock && adapter.pumpOnce().hadBlock, "blocked writer catches up in order");
    staging.producerStop();
    check(adapter.drainAndFinish().ok, "finish after catch-up");
}

void twoThreadProducerWriterDeliversInOrder() {
    constexpr int kBlocks = 40;
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(64, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-7");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind threaded take");
    std::atomic<bool> ok{true};
    std::thread producer([&] {
        for (int i = 0; i < kBlocks; ++i) {
            const auto p = pattern(2, 2, static_cast<std::uint8_t>(0x10 + i));
            const auto h = pattern(2, 2, static_cast<std::uint8_t>(0x80 + i));
            if (staging.tryEnqueue(ticket, framesOf({&p, &h}), 2,
                                   static_cast<std::uint32_t>(i * 2),
                                   std::array<bool, 2>{false, false}) != StagingError::none)
                ok = false;
        }
        staging.stopDrain();
    });
    WriterResult finishResult;
    std::thread writer([&] {
        while (staging.status().phase != StagingPhase::closed) {
            const WriterResult pumped = adapter.pumpOnce();
            if (!pumped.ok) { ok = false; break; }
            if (!pumped.hadBlock) std::this_thread::yield();
        }
        finishResult = adapter.drainAndFinish();
    });
    producer.join();
    writer.join();
    check(ok.load() && finishResult.ok, "threaded producer/writer completes");
    checkEq(programme.appends.size(), kBlocks, "programme saw every block");
    checkEq(host.appends.size(), kBlocks, "host saw every block");
    for (int i = 0; i < kBlocks; ++i) {
        check(programme.appends[static_cast<std::size_t>(i)].bytes ==
                  pattern(2, 2, static_cast<std::uint8_t>(0x10 + i)) &&
                  host.appends[static_cast<std::size_t>(i)].bytes ==
                      pattern(2, 2, static_cast<std::uint8_t>(0x80 + i)),
              "threaded blocks arrive in order with intact patterns");
    }
    check(programme.seals.size() == 1 && programme.seals[0] == 80, "threaded seal to 80 frames");
}

void overflowRequiresAckAndSealsCommonPrefix() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(2, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-8");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    const auto p1 = pattern(2, 2, 0x33), h1 = pattern(2, 2, 0x99);
    const auto p2 = pattern(2, 2, 0x55), h2 = pattern(2, 2, 0xAB);
    const auto p3 = pattern(2, 2, 0x22), h3 = pattern(2, 2, 0x88);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue committed block");
    check(adapter.pumpOnce().hadBlock, "pump the committed block");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::none, "enqueue pending 1");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 4, unmuted) == StagingError::none, "enqueue pending 2");
    check(staging.tryEnqueue(ticket, framesOf({&p3, &h3}), 2, 6, unmuted) == StagingError::full, "ring full: overflow recorded");
    const WriterResult overflowed = adapter.pumpOnce();
    check(!overflowed.ok && overflowed.error == WriterError::overflow && !overflowed.hadBlock,
          "pump surfaces overflow instead of pushing past the gap");
    check(adapter.phase() == WriterPhase::bound &&
              adapter.error() == WriterError::overflow &&
              adapter.ticket() == ticket,
          "overflow records the reason immediately while awaiting the abort ack");
    check(staging.status().phase == StagingPhase::aborting && staging.status().pending == 2 &&
              staging.status().overflowCount == 1 &&
              staging.status().enqueued == 3 && staging.status().nextFrame == 6,
          "abort requested, pending blocks retained until the ack");
    check(take.status().phase == CoordinatorPhase::running && programme.seals.empty(),
          "coordinator untouched before the ack");
    const WriterResult retriedPump = adapter.pumpOnce();
    const WriterResult retriedFinish = adapter.drainAndFinish();
    check(!retriedPump.ok && retriedPump.error == WriterError::overflow &&
              !retriedPump.hadBlock && !retriedFinish.ok &&
              retriedFinish.error == WriterError::overflow &&
              adapter.phase() == WriterPhase::bound &&
              adapter.error() == WriterError::overflow &&
              staging.status().phase == StagingPhase::aborting &&
              staging.status().pending == 2 && staging.status().enqueued == 3 &&
              staging.status().overflowCount == 1 &&
              take.status().phase == CoordinatorPhase::running &&
              programme.seals.empty() && host.seals.empty(),
          "pending overflow is not retryable and neither retries nor finishes the take");
    check(adapter.requestAbort(StagingAbortReason::interrupted) &&
              staging.status().abortRequested &&
              staging.status().abortReason.has_value() &&
              *staging.status().abortReason == StagingAbortReason::overflow,
          "repeat abort request preserves the first overflow reason");
    check(!adapter.completeAbort().ok, "completeAbort refuses before producer quiesce");
    check(take.status().phase == CoordinatorPhase::running, "coordinator still running after refused completion");
    staging.producerStop();
    check(adapter.completeAbort().ok, "ack lets the abort complete");
    check(adapter.phase() == WriterPhase::aborted, "adapter aborted");
    check(take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::overflow,
          "coordinator failed as overflow, not stopped or complete");
    check(programme.seals.size() == 1 && programme.seals[0] == 2 && host.seals.size() == 1 && host.seals[0] == 2,
          "sinks sealed exactly once to the 2-frame common prefix");
    checkEq(staging.status().dropped, 2, "pending blocks discarded by the completed abort");
    check(!adapter.pumpOnce().ok && !adapter.drainAndFinish().ok, "no finish after an abort");
    check(programme.seals.size() == 1, "no second seal after an abort");
}

void interruptedAbortViaAckAndDuplicateTerminalRequest() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-9");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue");
    check(adapter.pumpOnce().hadBlock, "pump one block");
    check(adapter.requestAbort(StagingAbortReason::interrupted), "request interrupted abort");
    check(!adapter.completeAbort().ok, "completion waits for the ack");
    check(take.status().phase == CoordinatorPhase::running, "coordinator still running while aborting");
    staging.producerStop();
    check(adapter.completeAbort().ok, "ack completes the abort");
    check(take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::interrupted,
          "coordinator failed as interrupted");
    check(programme.seals.size() == 1 && programme.seals[0] == 2, "sealed to the pumped prefix");
    check(!adapter.requestAbort(StagingAbortReason::overflow), "same-ticket request after abort rejected");
    check(staging.status().abortReason.has_value() &&
              *staging.status().abortReason == StagingAbortReason::interrupted,
          "sealed interrupted reason survives a duplicate request");
    check(!adapter.abort(StagingAbortReason::overflow).ok, "convenience abort after abort rejected");
    check(programme.seals.size() == 1, "no second seal from duplicate abort attempts");
}

void sinkFailureSealsCommonPrefixAndBlocksFinish() {
    RecordingSink programme, host;
    programme.failOnCall = 2; // Second programme batch fails.
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-10");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    const auto p1 = pattern(2, 2, 0x33), h1 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue 0");
    check(adapter.pumpOnce().hadBlock, "first block pushes");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::none, "enqueue 1");
    const WriterResult failed = adapter.pumpOnce();
    check(!failed.ok && failed.error == WriterError::sink && failed.hadBlock, "sink failure reported on the push");
    check(adapter.phase() == WriterPhase::failed && take.status().phase == CoordinatorPhase::failed,
          "adapter and coordinator both failed, never complete");
    check(programme.seals.size() == 1 && programme.seals[0] == 2 && host.seals.size() == 1 && host.seals[0] == 2,
          "core sealed both sinks once to the 2-frame common prefix");
    check(!adapter.drainAndFinish().ok, "finish is blocked after a sink failure");
    check(programme.seals.size() == 1, "blocked finish adds no seal");
    check(!adapter.bind(ticket), "failed adapter refuses rebind");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink,
          "failed rebind preserves the first failure and phase");

    // Same failure through drainAndFinish: stopDrain must not
    // turn a failed drain into a finish.
    RecordingSink programme2, host2;
    programme2.failOnCall = 2;
    MultiTrackTakeCoordinator take2(2);
    MultiTrackStaging staging2(4, 2, 2, 2);
    const TakeTicket ticket2 = runningTake(take2, staging2, programme2, host2, "writer-11");
    StagingWriterAdapter adapter2(staging2, take2);
    check(adapter2.bind(ticket2), "bind second fixture");
    check(staging2.tryEnqueue(ticket2, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue 0 second");
    check(staging2.tryEnqueue(ticket2, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::none, "enqueue 1 second");
    const WriterResult drained = adapter2.drainAndFinish();
    check(!drained.ok && drained.error == WriterError::sink, "drainAndFinish fails on the sink batch, no finish");
    check(take2.status().phase == CoordinatorPhase::failed &&
              programme2.seals.size() == 1 && programme2.seals[0] == 2,
          "drain failure seals once to the common prefix only");
}


void failedSinkFailureClosesStagingViaAckPreservingError() {
    // A sink failure fails the adapter, but the staging ring stays
    // open and the producer can still write. The request/ack close
    // must still work from failed -- without sealing again and
    // without overwriting the sink failure.
    RecordingSink programme, host;
    programme.failOnCall = 2; // Second programme batch fails.
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-12");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    const auto p1 = pattern(2, 2, 0x33), h1 = pattern(2, 2, 0x99);
    const auto p2 = pattern(2, 2, 0x55), h2 = pattern(2, 2, 0xAB);
    const auto p3 = pattern(2, 2, 0x22), h3 = pattern(2, 2, 0x88);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue 0");
    check(adapter.pumpOnce().hadBlock, "first block pushes");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::none, "enqueue 1");
    const WriterResult failed = adapter.pumpOnce();
    check(!failed.ok && failed.error == WriterError::sink && failed.hadBlock, "sink failure reported");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink &&
              take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::sink,
          "adapter and coordinator failed on the sink error");
    check(staging.status().phase == StagingPhase::open, "staging still open after the push failure");
    // An old/foreign ticket is rejected while the ring is open.
    check(staging.tryEnqueue(TakeTicket{ticket.generation + 1, ticket.serial},
                             framesOf({&p2, &h2}), 2, 4, unmuted) == StagingError::stale_ticket,
          "foreign ticket rejected while failed");
    checkEq(staging.status().pending, 0, "stale ticket enqueues nothing");
    // The producer can still write until the writer requests the abort.
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 4, unmuted) == StagingError::none,
          "producer still writes into the open ring after failure");
    check(adapter.requestAbort(StagingAbortReason::interrupted), "request abort from failed");
    check(adapter.requestAbort(StagingAbortReason::overflow), "repeat request is idempotent");
    check(staging.status().abortReason.has_value() &&
              *staging.status().abortReason == StagingAbortReason::interrupted,
          "first abort reason frozen from failed");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink,
          "request from failed preserves the sink failure");
    check(!adapter.completeAbort().ok, "completion waits for the producer ack");
    // A refused enqueue under the request acks the producer.
    check(staging.tryEnqueue(ticket, framesOf({&p3, &h3}), 2, 6, unmuted) == StagingError::wrong_state,
          "producer attempt under the request is refused and acks");
    check(adapter.completeAbort().ok, "ack completes the staging close from failed");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink,
          "cleanup from failed preserves phase and sink error");
    check(staging.status().phase == StagingPhase::aborted, "staging aborted, not left open");
    checkEq(staging.status().dropped, 1, "pending block discarded by the completed abort");
    check(take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::sink,
          "coordinator failure unchanged: no second abort");
    check(programme.seals.size() == 1 && programme.seals[0] == 2 && host.seals.size() == 1 && host.seals[0] == 2,
          "exactly one seal to the 2-frame common prefix, no double seal");
    check(!adapter.completeAbort().ok && !adapter.requestAbort(StagingAbortReason::overflow) &&
              !adapter.abort(StagingAbortReason::overflow).ok,
          "duplicate terminal calls from failed are rejected");
    check(!adapter.pumpOnce().ok && !adapter.drainAndFinish().ok, "no work after failed cleanup");
    check(staging.tryEnqueue(ticket, framesOf({&p3, &h3}), 2, 6, unmuted) == StagingError::wrong_state,
          "producer writes nothing after the staging abort");
    check(programme.seals.size() == 1, "no second seal from duplicate attempts");
}

void failedDrainSinkFailureClosesStaging() {
    // The writer's consumer-side drain must not acknowledge producer
    // quiescence, so cleanup still waits for the real producer ack.
    RecordingSink programme, host;
    programme.failOnCall = 2;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-13");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    const auto p1 = pattern(2, 2, 0x33), h1 = pattern(2, 2, 0x99);
    const auto p2 = pattern(2, 2, 0x55), h2 = pattern(2, 2, 0xAB);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue 0");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::none, "enqueue 1");
    check(staging.tryEnqueue(ticket, framesOf({&p2, &h2}), 2, 4, unmuted) == StagingError::none, "enqueue 2");
    const WriterResult drained = adapter.drainAndFinish();
    check(!drained.ok && drained.error == WriterError::sink, "drain fails on the sink batch");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink,
          "failed on the sink error after drain");
    check(staging.status().phase == StagingPhase::draining, "ring left draining, not closed");
    checkEq(staging.status().pending, 1, "one block still pending after the failed drain");
    check(adapter.requestAbort(StagingAbortReason::interrupted), "request abort from drain failure");
    check(!staging.status().producerQuiesced, "consumer drain did not ack the producer");
    check(!adapter.completeAbort().ok, "drain cleanup waits for the producer ack");
    staging.producerStop();
    check(adapter.completeAbort().ok, "producer ack completes the drain cleanup");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink,
          "drain cleanup preserves the sink failure");
    check(staging.status().phase == StagingPhase::aborted, "staging aborted after drain failure");
    checkEq(staging.status().dropped, 1, "pending block discarded by the drain cleanup");
    check(programme.seals.size() == 1 && programme.seals[0] == 2 && host.seals.size() == 1,
          "one seal only after drain cleanup");
    check(!adapter.completeAbort().ok, "duplicate completion rejected after drain cleanup");
}

void failedAdapterWithTerminalCoordinatorClosesStagingOnly() {
    // Coordinator rejected the push because another owner stopped
    // the take first (already sealed). The adapter fails, then
    // closes the staging ring without touching the coordinator.
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-14");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none, "enqueue");
    check(take.stop().ok, "coordinator stopped by another owner");
    check(take.status().phase == CoordinatorPhase::idle && programme.seals.size() == 1,
          "stop sealed the sinks exactly once");
    const WriterResult failed = adapter.pumpOnce();
    check(!failed.ok && failed.error == WriterError::wrong_state && !failed.hadBlock,
          "push against a stopped coordinator fails before dequeue");
    check(adapter.phase() == WriterPhase::failed && staging.status().phase == StagingPhase::open,
          "adapter failed, staging still open");
    check(adapter.requestAbort(StagingAbortReason::interrupted), "request abort from failed");
    staging.producerStop();
    check(adapter.completeAbort().ok, "staging close completes without a coordinator abort");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::wrong_state,
          "first failure preserved, coordinator untouched");
    check(staging.status().phase == StagingPhase::aborted, "staging aborted");
    check(programme.seals.size() == 1 && host.seals.size() == 1, "no second seal on terminal coordinator");
}

void threadedFailedWriterProducerKeepsTrying() {
    // The producer keeps enqueueing after the writer's sink
    // failure until the abort request refuses it; the writer then
    // completes the ack handshake. Two distinguishable tracks.
    RecordingSink programme, host;
    programme.failOnCall = 2; // Second programme batch fails.
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(64, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-15");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind threaded failed take");
    std::atomic<bool> ok{true};
    std::atomic<bool> producerExited{false};
    std::thread producer([&] {
        const std::array<bool, 2> unmuted{false, false};
        std::uint32_t block = 0;
        for (int attempt = 0; attempt < 20000; ++attempt) {
            // Backpressure: never let the bounded ring fill, so the
            // only failure under test is the sink fault.
            // Under an abort request, attempt once more so the
            // refused enqueue acks the producer.
            if (staging.status().pending >= 2 && !staging.status().abortRequested) {
                std::this_thread::yield(); continue;
            }
            const auto p = pattern(2, 2, static_cast<std::uint8_t>(0x10 + block));
            const auto h = pattern(2, 2, static_cast<std::uint8_t>(0x80 + block));
            const StagingError result = staging.tryEnqueue(ticket, framesOf({&p, &h}), 2,
                                                           block * 2, unmuted);
            if (result == StagingError::none) { ++block; continue; }
            if (result == StagingError::wrong_state) break; // Acked by the abort request.
            if (result == StagingError::full) { std::this_thread::yield(); continue; }
            ok = false; break;
        }
        producerExited = true;
    });
    WriterResult firstFailure;
    WriterResult cleanup;
    std::thread writer([&] {
        for (int attempt = 0; attempt < 20000; ++attempt) {
            const WriterResult pumped = adapter.pumpOnce();
            if (!pumped.ok) { firstFailure = pumped; break; }
            if (!pumped.hadBlock) std::this_thread::yield();
        }
        if (firstFailure.ok) { ok = false; return; }
        if (!adapter.requestAbort(StagingAbortReason::interrupted)) { ok = false; return; }
        for (int attempt = 0; attempt < 20000 && !staging.status().producerQuiesced; ++attempt)
            std::this_thread::yield();
        cleanup = adapter.completeAbort();
    });
    producer.join();
    writer.join();
    check(ok.load() && producerExited.load(), "producer exits via the abort ack");
    check(!firstFailure.ok && firstFailure.error == WriterError::sink, "threaded writer fails on the sink");
    check(cleanup.ok, "threaded ack completes the staging close from failed");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink,
          "threaded cleanup preserves the sink failure");
    check(staging.status().phase == StagingPhase::aborted, "threaded staging aborted");
    check(take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::sink,
          "threaded coordinator stays on the sink failure");
    check(programme.seals.size() == 1 && programme.seals[0] == 2 && host.seals.size() == 1 && host.seals[0] == 2,
          "threaded sinks sealed exactly once to 2 frames");
}

void staleAdapterCannotFinishOrUnmuteNewerTake() {
    // Stale drainAndFinish must not finish a newer take.
    {
        RecordingSink p1, h1, p2, h2;
        MultiTrackTakeCoordinator take(2);
        MultiTrackStaging staging(2, 2, 2, 2);
        const TakeTicket ticket1 = runningTake(take, staging, p1, h1, "writer-16");
        StagingWriterAdapter oldAdapter(staging, take);
        check(oldAdapter.bind(ticket1), "bind old adapter for finish test");
        check(staging.stopDrain(), "old ring closes empty");
        check(staging.status().phase == StagingPhase::closed, "old ring closed");
        check(take.stop().ok, "stop old take");
        const auto roster = programmeHost();
        check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "writer-17", 2}).ok,
              "arm newer take");
        check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &p2},
                                       SinkBinding{TrackKind::Host, &h2}}), "writer-17", 2).ok,
              "bind newer sinks");
        const auto [begun, ticket2] = take.begin(2);
        check(begun.ok && ticket2.has_value(), "begin newer take");
        const WriterResult stale = oldAdapter.drainAndFinish();
        check(!stale.ok && take.status().phase == CoordinatorPhase::running,
              "stale adapter cannot finish the newer take");
        check(p2.seals.empty() && h2.seals.empty(), "stale finish seals no newer sink");
        check(oldAdapter.phase() == WriterPhase::failed && oldAdapter.error() == WriterError::stale_ticket,
              "stale finish fails the old adapter");
        check(take.finish().ok, "newer take still finishes normally");
    }

    // Stale pumpOnce must not dequeue or unmute the newer take before
    // its push is rejected.
    {
        RecordingSink p1, h1, p2, h2;
        MultiTrackTakeCoordinator take(2);
        MultiTrackStaging staging(2, 2, 2, 2);
        const TakeTicket ticket1 = runningTake(take, staging, p1, h1, "writer-18");
        StagingWriterAdapter oldAdapter(staging, take);
        check(oldAdapter.bind(ticket1), "bind old adapter for unmute test");
        const std::array<bool, 2> unmuted{false, false};
        const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
        check(staging.tryEnqueue(ticket1, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none,
              "old block queued");
        check(take.stop().ok, "stop first take");
        const auto roster = programmeHost();
        check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, "writer-19", 2}).ok,
              "arm second take");
        check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &p2},
                                       SinkBinding{TrackKind::Host, &h2}}), "writer-19", 2).ok,
              "bind second sinks");
        const auto [begun, ticket2] = take.begin(2);
        check(begun.ok && ticket2.has_value(), "begin second take");
        check(take.setMuted(TrackKind::Host, true), "mute host on second take");
        const WriterResult stale = oldAdapter.pumpOnce();
        check(!stale.ok && stale.error == WriterError::stale_ticket && !stale.hadBlock,
              "stale pump rejected before dequeue or setMuted");
        checkEq(staging.status().pending, 1, "old queued block was not consumed");
        check(p2.appends.empty() && h2.appends.empty(), "stale pump wrote no newer sink");
        const auto p = pattern(2, 2, 0x22), h = pattern(2, 2, 0x88);
        check(take.push(*ticket2, framesOf({&p, &h}), 2, 0).ok, "newer take keeps pushing");
        check(p2.appends.size() == 1 && p2.appends[0].bytes == p,
              "newer programme payload intact");
        check(h2.appends.size() == 1 && h2.appends[0].bytes.size() == h.size() &&
                  allZero(h2.appends[0].bytes),
              "newer host stayed muted; stale adapter did not unmute it");
        check(take.finish().ok, "second take finishes");
    }
}

void drainCannotAcknowledgeAbortForProducer() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(2, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-20");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none,
          "enqueue before abort request");
    check(adapter.requestAbort(StagingAbortReason::interrupted), "request abort");
    const WriterResult drained = adapter.drainAndFinish();
    check(!drained.ok, "drainAndFinish refuses while abort is pending");
    check(staging.status().phase == StagingPhase::aborting && !staging.status().producerQuiesced,
          "writer drain did not ack producer quiescence");
    check(!adapter.completeAbort().ok, "completeAbort still waits for producer");
    staging.producerStop();
    check(adapter.completeAbort().ok, "real producer ack completes abort");
    check(take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::interrupted,
          "coordinator failed as interrupted");
    check(programme.seals.size() == 1 && programme.seals[0] == 0 && host.seals.size() == 1 &&
              host.seals[0] == 0,
          "abort sealed each sink exactly once to 0");
}

void overflowAfterClosedRingSealsRunningCoordinatorOnce() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(1, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-21");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    const auto p1 = pattern(2, 2, 0x33), h1 = pattern(2, 2, 0x99);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none,
          "fill capacity-one ring");
    check(staging.tryEnqueue(ticket, framesOf({&p1, &h1}), 2, 2, unmuted) == StagingError::full,
          "overflow recorded");
    check(staging.stopDrain(), "producer stops acceptance");
    StagedBlockView view;
    check(staging.tryDequeue(view), "dequeue drains and closes ring");
    check(staging.status().phase == StagingPhase::closed && staging.status().overflowed,
          "closed ring holds overflow evidence");
    const WriterResult failed = adapter.pumpOnce();
    check(!failed.ok && failed.error == WriterError::overflow && !failed.hadBlock,
          "overflow on a closed ring is reported");
    check(adapter.phase() == WriterPhase::aborted && adapter.error() == WriterError::overflow,
          "adapter is terminal after overflow cleanup");
    check(take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::overflow,
          "coordinator sealed exactly once as overflow, not left running");
    check(programme.seals.size() == 1 && programme.seals[0] == 0 && host.seals.size() == 1 &&
              host.seals[0] == 0,
          "terminal overflow seals the common prefix once");
    check(!adapter.pumpOnce().ok && !adapter.drainAndFinish().ok && !adapter.completeAbort().ok,
          "no further work after terminal overflow cleanup");
    check(programme.seals.size() == 1 && host.seals.size() == 1, "no second seal");
}

void failedFinishSealReportsSealDetail() {
    RecordingSink programme, host;
    host.failSeal = true;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 2);
    const TakeTicket ticket = runningTake(take, staging, programme, host, "writer-22");
    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind");
    const std::array<bool, 2> unmuted{false, false};
    const auto p0 = pattern(2, 2, 0x11), h0 = pattern(2, 2, 0x77);
    check(staging.tryEnqueue(ticket, framesOf({&p0, &h0}), 2, 0, unmuted) == StagingError::none,
          "enqueue one block");
    staging.producerStop();
    const WriterResult failed = adapter.drainAndFinish();
    check(!failed.ok && failed.error == WriterError::seal, "failed seal reports seal, not sink");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::seal,
          "adapter records seal failure");
    const CoordinatorStatus status = take.status();
    check(status.phase == CoordinatorPhase::failed && status.error == CoordinatorError::seal,
          "coordinator records seal detail");
    check(status.multi.has_value() && status.multi->committed == 2 && !status.multi->recovered,
          "committed prefix retained with recovered false");
    check(programme.seals.size() == 1 && programme.seals[0] == 2 && host.seals.size() == 1 &&
              host.seals[0] == 2,
          "both sinks sealed once to the committed prefix");
}

void foreignCoordinatorTicketCannotCrossWrite() {
    // Two independent coordinators, each with its own two-track
    // staging and sinks, both issue generation 1 / serial 1.
    // Only the issuer distinguishes them; every cross use of a
    // ticket must be refused with no sink, counter or phase change.
    RecordingSink pa, ha, pb, hb;
    MultiTrackTakeCoordinator takeA(2), takeB(2);
    MultiTrackStaging stagingA(4, 2, 2, 4), stagingB(4, 2, 2, 4);
    const TakeTicket ticketA = runningTake(takeA, stagingA, pa, ha, "cross-a");
    const TakeTicket ticketB = runningTake(takeB, stagingB, pb, hb, "cross-b");
    checkEq(ticketA.generation, ticketB.generation, "both coordinators issue generation 1");
    checkEq(ticketA.serial, ticketB.serial, "both coordinators issue serial 1");
    check(ticketA.issuer != 0 && ticketB.issuer != 0 && ticketA.issuer != ticketB.issuer,
          "issuers distinguish the two gates");
    check(takeA.status().issuer == ticketA.issuer && takeB.status().issuer == ticketB.issuer,
          "coordinator status reports its issuer");

    const std::array<bool, 2> unmuted{false, false};
    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);

    // Coordinator push with a foreign ticket: no sink, no counter.
    check(takeB.push(ticketA, framesOf({&p, &h}), 4, 0).error == TakeError::stale_ticket,
          "foreign ticket cannot push coordinator B");
    check(takeA.push(ticketB, framesOf({&p, &h}), 4, 0).error == TakeError::stale_ticket,
          "foreign ticket cannot push coordinator A");
    check(takeA.status().acceptedFrames == 0 && takeB.status().acceptedFrames == 0 &&
              takeA.status().phase == CoordinatorPhase::running &&
              takeB.status().phase == CoordinatorPhase::running,
          "foreign pushes move no counter or phase");
    check(pa.appends.empty() && ha.appends.empty() && pb.appends.empty() && hb.appends.empty(),
          "foreign pushes touch no sink");

    // Foreign abort seals nothing and leaves the take running.
    check(takeA.abort(ticketB, AbortReason::overflow).error == TakeError::stale_ticket,
          "foreign ticket cannot abort coordinator A");
    check(takeA.status().phase == CoordinatorPhase::running && pa.seals.empty() && ha.seals.empty(),
          "foreign abort seals nothing");

    // Staging bound by A rejects B's ticket (and vice versa).
    check(stagingA.tryEnqueue(ticketB, framesOf({&p, &h}), 4, 0, unmuted) == StagingError::stale_ticket,
          "foreign ticket cannot enqueue into staging A");
    check(stagingB.tryEnqueue(ticketA, framesOf({&p, &h}), 4, 0, unmuted) == StagingError::stale_ticket,
          "foreign ticket cannot enqueue into staging B");
    check(stagingA.status().enqueued == 0 && stagingA.status().nextFrame == 0 &&
              stagingA.status().phase == StagingPhase::open,
          "foreign enqueue leaves staging A untouched");
    check(!stagingA.requestAbort(ticketB, StagingAbortReason::overflow) &&
              !stagingA.completeAbort(ticketB),
          "foreign ticket cannot abort staging A");
    check(stagingA.status().phase == StagingPhase::open, "foreign staging abort changes nothing");

    // The cross-wiring itself: an adapter on B's coordinator over
    // A's staging (and the reverse) must refuse B's/A's ticket.
    StagingWriterAdapter cross(stagingA, takeB);
    check(!cross.bind(ticketB), "adapter on B over A's staging refuses B's ticket");
    check(cross.phase() == WriterPhase::idle && cross.error() == WriterError::stale_ticket,
          "cross bind stays idle with stale_ticket");
    StagingWriterAdapter reverse(stagingB, takeA);
    check(!reverse.bind(ticketA), "adapter on A over B's staging refuses A's ticket");
    StagingWriterAdapter adapterA(stagingA, takeA);
    check(!adapterA.bind(ticketB), "adapter on A refuses B's ticket");
    check(adapterA.bind(ticketA), "correct adapter still binds after foreign refusals");

    // Each pair then writes only its own sinks.
    StagingWriterAdapter adapterB(stagingB, takeB);
    check(adapterB.bind(ticketB), "adapter B binds its own ticket");
    check(stagingA.tryEnqueue(ticketA, framesOf({&p, &h}), 4, 0, unmuted) == StagingError::none,
          "own ticket enqueues into staging A");
    check(stagingB.tryEnqueue(ticketB, framesOf({&p, &h}), 4, 0, unmuted) == StagingError::none,
          "own ticket enqueues into staging B");
    const WriterResult pumpedA = adapterA.pumpOnce();
    check(pumpedA.ok && pumpedA.hadBlock, "pump A writes its block");
    check(pa.appends.size() == 1 && pa.appends[0].bytes == p && ha.appends.size() == 1 &&
              ha.appends[0].bytes == h,
          "A's sinks receive A's block");
    check(pb.appends.empty() && hb.appends.empty(), "pumping A writes nothing to B");
    const WriterResult pumpedB = adapterB.pumpOnce();
    check(pumpedB.ok && pumpedB.hadBlock, "pump B writes its block");
    check(pb.appends.size() == 1 && pb.appends[0].bytes == p && hb.appends.size() == 1 &&
              hb.appends[0].bytes == h,
          "B's sinks receive B's block");
    check(pa.appends.size() == 1 && ha.appends.size() == 1, "pumping B writes nothing more to A");
}

void noAllocHotPathQueriesAndStaleForeignRejection() {
    // Query parity while running, with a destination long enough
    // that copying the armed plan or the bound destination would
    // allocate beyond the small-string buffer.
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 4);
    constexpr const char* kLongDestination = "writer-noalloc-long-destination-id";
    const TakeTicket ticket = runningTake(take, staging, programme, host, kLongDestination);
    check(take.phase() == CoordinatorPhase::running, "phase() reports running");
    check(take.currentTicket() == ticket, "currentTicket() reports the bound ticket");
    check(take.currentPlanGeneration().has_value() &&
              *take.currentPlanGeneration() == ticket.generation,
          "currentPlanGeneration() reports the plan generation");
    check(take.authorization().currentPlanGeneration() == take.currentPlanGeneration(),
          "gate and coordinator plan generations agree");
    const CoordinatorStatus snapshot = take.status(); // Allocating; outside the hot path.
    check(snapshot.phase == take.phase() && snapshot.ticket == take.currentTicket() &&
              snapshot.plan.has_value() &&
              snapshot.plan->generation == *take.currentPlanGeneration(),
          "non-allocating queries agree with status()");

    StagingWriterAdapter adapter(staging, take);
    check(adapter.bind(ticket), "bind long-destination take");

    // Empty pump: no heap allocation at all.
    const std::size_t before = g_allocationProbe.calls;
    const WriterResult empty = adapter.pumpOnce();
    checkEq(g_allocationProbe.calls, before, "empty pump performs no heap allocation");
    check(empty.ok && !empty.hadBlock, "empty pump is a no-block success");

    // Empty pump with the next allocation forced to fail: a
    // status() copy inside activeTicketError() would throw
    // bad_alloc out of a noexcept function and terminate.
    g_allocationProbe.failNext = true;
    const WriterResult guarded = adapter.pumpOnce();
    g_allocationProbe.failNext = false; // Disarm before any teardown allocation.
    check(guarded.ok && !guarded.hadBlock, "empty pump survives a forced next-allocation failure");
    check(programme.appends.empty() && host.appends.empty(), "guarded empty pump wrote nothing");

    // Idle queries: no current ticket and no plan generation.
    check(take.stop().ok, "stop long-destination take for idle query checks");
    check(take.phase() == CoordinatorPhase::idle, "phase() reports idle after stop");
    check(take.currentTicket() == TakeTicket{}, "currentTicket() is empty when not running");
    check(!take.currentPlanGeneration().has_value(), "currentPlanGeneration() is empty when idle");

    // Stale pump under a forced allocation failure: the old
    // adapter must still be rejected, without allocating.
    RecordingSink p2, h2;
    const auto roster = programmeHost();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                              "writer-noalloc-second-destination", 2}).ok,
          "arm second take after stop");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &p2},
                                   SinkBinding{TrackKind::Host, &h2}}),
                         "writer-noalloc-second-destination", 2).ok,
          "bind second sinks");
    const auto [begun, ticket2] = take.begin(2);
    check(begun.ok && ticket2.has_value() && *ticket2 != ticket,
          "begin second take issues a different ticket");
    check(take.currentTicket() == *ticket2 &&
              take.currentPlanGeneration().has_value() &&
              *take.currentPlanGeneration() == 2,
          "queries track the newer take");
    g_allocationProbe.failNext = true;
    const WriterResult stale = adapter.pumpOnce();
    g_allocationProbe.failNext = false; // Disarm before any teardown allocation.
    check(!stale.ok && stale.error == WriterError::stale_ticket && !stale.hadBlock,
          "stale pump is rejected without allocating");
    check(p2.appends.empty() && h2.appends.empty(), "stale pump wrote no newer sink");
    check(take.finish().ok, "newer take still finishes");

    // Foreign rejection is unchanged: two gates share generation
    // and serial, only the issuer differs.
    RecordingSink fa, ha, fb, hb;
    MultiTrackTakeCoordinator takeA(2), takeB(2);
    MultiTrackStaging stagingA(2, 2, 2, 2), stagingB(2, 2, 2, 2);
    const TakeTicket ticketA = runningTake(takeA, stagingA, fa, ha, "writer-noalloc-foreign-a");
    const TakeTicket ticketB = runningTake(takeB, stagingB, fb, hb, "writer-noalloc-foreign-b");
    check(ticketA.generation == ticketB.generation && ticketA.serial == ticketB.serial &&
              ticketA.issuer != ticketB.issuer,
          "foreign fixtures share generation/serial only");
    StagingWriterAdapter cross(stagingA, takeA);
    check(!cross.bind(ticketB) && cross.error() == WriterError::stale_ticket,
          "foreign ticket is still refused");
    check(cross.bind(ticketA), "own ticket binds after the foreign refusal");
    check(takeA.currentTicket() == ticketA && takeB.currentTicket() == ticketB,
          "currentTicket() distinguishes foreign gates");
}

} // namespace

int main() {
    try {
        drainWaitsForGenuineProducerQuiescence();
        happyPathOrderFrozenMuteThenDrainFinish();
        drainAndFinishDrainsQueuedWithoutPriorPump();
        bindRejectsWrongTicketAndGeometry();
        producerQueueIsDecoupledFromBlockedWriter();
        twoThreadProducerWriterDeliversInOrder();
        overflowRequiresAckAndSealsCommonPrefix();
        interruptedAbortViaAckAndDuplicateTerminalRequest();
        sinkFailureSealsCommonPrefixAndBlocksFinish();
        failedSinkFailureClosesStagingViaAckPreservingError();
        failedDrainSinkFailureClosesStaging();
        failedAdapterWithTerminalCoordinatorClosesStagingOnly();
        threadedFailedWriterProducerKeepsTrying();
        staleAdapterCannotFinishOrUnmuteNewerTake();
        drainCannotAcknowledgeAbortForProducer();
        overflowAfterClosedRingSealsRunningCoordinatorOnce();
        failedFinishSealReportsSealDetail();
        foreignCoordinatorTicketCannotCrossWrite();
        noAllocHotPathQueriesAndStaleForeignRejection();
        std::cout << "multitrack_writer: staging -> coordinator adapter ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
