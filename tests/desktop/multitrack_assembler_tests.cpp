// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::multitrack_assembler. No
// devices, permissions, files, audio or recordings; two small
// deterministic two-thread cases use in-memory sinks and bounded
// test barriers only. Compile directly with
//   g++ -std=c++20 -pthread -Iapps/native tests/desktop/multitrack_assembler_tests.cpp apps/native/audio/multitrack.cpp -o multitrack_assembler_tests
// The assembler is exercised only against the real
// MultiTrackStaging and a real running MultiTrackTakeCoordinator:
// bind() is authorized by the coordinator's current plan, never
// by a caller-supplied roster alone. Synthetic distinct payloads
// per track make a swapped, duplicated or zero-filled submission
// visible. This is device-independent: chunks assert a shared
// clock domain, but no real asynchronous clock synchronisation
// is claimed. The threaded cases are synthetic producer ->
// SameClockStemAssembler -> bounded staging -> StagingWriterAdapter
// -> coordinator -> in-memory mock sinks; they claim no
// hard-realtime or scheduling-latency bound.
#include "audio/multitrack_assembler.hpp"
#include "audio/multitrack_writer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Synthetic allocation probe: only the allocation-failure bind
// test arms failNext, so that one coordinator.status() copy throws
// std::bad_alloc and bind() must fail closed instead of binding.
namespace {
struct AllocationProbe {
    bool failNext = false;
};
AllocationProbe g_allocationProbe;
} // namespace

void* operator new(std::size_t size) {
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
using namespace fw::multitrack_assembler;
using namespace fw::multitrack_staging;
using namespace fw::multitrack_take;
using namespace fw::multitrack_writer;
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
bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t byte) { return byte == 0; });
}
std::vector<MultiTrackFrame> framesOf(std::initializer_list<const std::vector<std::uint8_t>*> payloads) {
    std::vector<MultiTrackFrame> frames;
    for (const auto* payload : payloads) frames.push_back(MultiTrackFrame{*payload});
    return frames;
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

struct AppendRecord {
    std::vector<std::uint8_t> bytes;
    std::uint32_t firstFrame = 0;
};

class RecordingSink : public MultiTrackSink {
public:
    std::vector<AppendRecord> appends;
    std::vector<std::uint32_t> seals;
    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        appends.push_back(AppendRecord{std::vector<std::uint8_t>(bytes.begin(), bytes.end()), firstFrame});
        return true;
    }
    bool seal(std::uint32_t committed) noexcept override {
        seals.push_back(committed);
        return true;
    }
};

// Tiny two-party test barrier with a finite wait. The timeout is only
// a deadlock guard, never a timing threshold for the assertions: the
// blocked writer is held at a barrier until the producer has observed
// its bounded accept() results. A timed-out barrier releases every
// waiter instead of hanging forever.
class BoundedBarrier {
public:
    explicit BoundedBarrier(std::size_t parties) : parties_(parties) {}
    BoundedBarrier(const BoundedBarrier&) = delete;
    BoundedBarrier& operator=(const BoundedBarrier&) = delete;

    bool arriveAndWait() noexcept {
        try {
            std::unique_lock<std::mutex> lock(mutex_);
            if (timedOut_) return false;
            const std::uint64_t generation = generation_;
            if (++arrived_ == parties_) {
                arrived_ = 0;
                ++generation_;
                cv_.notify_all();
                return true;
            }
            const bool woke = cv_.wait_for(lock, std::chrono::seconds(5), [&] {
                return generation_ != generation || timedOut_;
            });
            if (!woke || timedOut_) {
                timedOut_ = true;
                arrived_ = 0;
                ++generation_;
                cv_.notify_all();
                return false;
            }
            return true;
        } catch (...) {
            timedOut_ = true;
            return false;
        }
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::size_t parties_;
    std::size_t arrived_ = 0;
    std::uint64_t generation_ = 0;
    bool timedOut_ = false;
};

// Reuses RecordingSink but stalls on its first append until the test
// orchestrator releases the explicit barrier. The sink is held while
// its consumer thread is inside coordinator.push(); the producer
// thread therefore runs the real assembler/staging boundary while
// the sink is deterministically still blocked.
class StallingRecordingSink final : public RecordingSink {
public:
    BoundedBarrier* stallEntered = nullptr;
    BoundedBarrier* stallRelease = nullptr;
    std::atomic<bool> stallTimedOut{false};
    std::atomic<bool> appendReturned{false};

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        if (stallEntered && stallRelease) {
            BoundedBarrier* entered = stallEntered;
            BoundedBarrier* release = stallRelease;
            stallEntered = nullptr;
            stallRelease = nullptr;
            if (!entered->arriveAndWait() || !release->arriveAndWait())
                stallTimedOut.store(true);
            appendReturned.store(true);
        }
        return RecordingSink::append(bytes, firstFrame);
    }
};

// Arm, bind sinks in plan order and begin the coordinator, then
// start the staging on the issued ticket. Returns the real ticket.
TakeTicket runTake(MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
                   std::span<const SinkBinding> bindings, std::span<const TakeTrack> roster,
                   std::string_view destination, std::uint64_t generation = 1) {
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                              std::string(destination), generation}).ok,
          "arm take");
    check(take.bindSinks(bindings, destination, generation).ok, "bind sinks in plan order");
    const auto [beginResult, ticketOpt] = take.begin(generation);
    check(beginResult.ok && ticketOpt.has_value(), "begin issues the ticket");
    check(staging.start(generation, *ticketOpt), "staging starts on the issued ticket");
    return *ticketOpt;
}

TakeTicket runProgrammeHost(MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
                            RecordingSink& programme, RecordingSink& host, std::string_view destination,
                            std::uint64_t generation = 1) {
    return runTake(take, staging,
                   std::array<SinkBinding, 2>{SinkBinding{TrackKind::Programme, &programme},
                                              SinkBinding{TrackKind::Host, &host}},
                   programmeHost(), destination, generation);
}

TakeTicket runProgrammeHostGuest(MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
                                 RecordingSink& programme, RecordingSink& host, RecordingSink& guest,
                                 std::string_view destination, std::uint64_t generation = 1) {
    return runTake(take, staging,
                   std::array<SinkBinding, 3>{SinkBinding{TrackKind::Programme, &programme},
                                              SinkBinding{TrackKind::Host, &host},
                                              SinkBinding{TrackKind::Guest, &guest}},
                   programmeHostGuest(), destination, generation);
}

std::unique_ptr<SameClockStemAssembler> boundAssembler(MultiTrackStaging& staging,
                                                       MultiTrackTakeCoordinator& take,
                                                       std::uint32_t bytesPerFrame,
                                                       std::uint32_t framesPerBlock,
                                                       const TakeTicket& ticket,
                                                       std::span<const TakeTrack> roster) {
    auto assembler = std::make_unique<SameClockStemAssembler>(staging, take, bytesPerFrame, framesPerBlock);
    check(assembler->bind(ticket.generation, ticket, kDomain, roster), "bind running take");
    return assembler;
}

void twoTrackOutOfOrderSamePeriodAssemblesOnceInPlanOrder() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-1");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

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
    RecordingSink programme, host, guest;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 3, 2, 8);
    const TakeTicket ticket = runProgrammeHostGuest(take, staging, programme, host, guest, "assembler-3track");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHostGuest());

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
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-dup");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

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
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-domain");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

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
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-skip");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h, 4, 4),
             AssemblerError::wrong_frame_range, "skipped interval (firstFrame 4 first) rejected");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h, 0, 2),
             AssemblerError::wrong_frame_range, "count other than the fixed period rejected");
    const auto shortPayload = pattern(3, 2, 0x77);
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, shortPayload, 0, 4),
             AssemblerError::bad_length, "payload shorter than count * bytesPerFrame rejected");
    checkErr(assembler->accept(TakeTicket{ticket.generation, ticket.serial + 1, ticket.issuer},
                               kDomain, TrackKind::Host, h, 0, 4),
             AssemblerError::stale_ticket, "wrong serial rejected");
    checkErr(assembler->accept(TakeTicket{ticket.generation, ticket.serial, ticket.issuer + 1},
                               kDomain, TrackKind::Host, h, 0, 4),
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
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-period");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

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
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(1, 2, 2, 8); // Capacity one block.
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-full");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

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

void stagingFullRecordsProducerQuiesceSoWriterCanAbort() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(1, 2, 2, 8); // Capacity one block.
    const TakeTicket ticket =
        runProgrammeHost(take, staging, programme, host, "assembler-full-writer-abort");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());
    StagingWriterAdapter writer(staging, take);
    check(writer.bind(ticket), "writer binds the overflow fixture");

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
    const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
    const auto p2 = pattern(4, 2, 0x55), h2 = pattern(4, 2, 0xAB);
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok, "interval 0 Programme");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed, "interval 0 commits");
    const WriterResult pumped0 = writer.pumpOnce();
    check(pumped0.ok && pumped0.hadBlock, "writer delivers the completed prefix block");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).ok, "interval 1 Programme");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4).committed, "interval 1 staged");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p2, 8, 4).ok, "interval 2 Programme");
    checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h2, 8, 4),
             AssemblerError::staging_full, "interval 2 rejected by the full ring");
    check(assembler->status().phase == AssemblerPhase::failed &&
              staging.status().overflowed && staging.status().producerQuiesced,
          "failed assembler records the producer quiesce on the still-bound staging");
    check(staging.status().phase == StagingPhase::open &&
              !staging.status().abortRequested && !staging.status().abortReason.has_value(),
          "producer quiesce is an ack only: it neither requests abort nor decides the first reason");

    const WriterResult overflow = writer.pumpOnce();
    check(!overflow.ok && overflow.error == WriterError::overflow && !overflow.hadBlock,
          "writer surfaces the overflow request");
    check(staging.status().phase == StagingPhase::aborting &&
              staging.status().abortReason.has_value() &&
              *staging.status().abortReason == StagingAbortReason::overflow &&
              take.status().phase == CoordinatorPhase::running,
          "writer owns the first abort reason and leaves the coordinator running until completion");
    const WriterResult aborted = writer.completeAbort();
    check(aborted.ok, "writer completes the abort via the assembler's recorded producer quiesce");
    check(writer.phase() == WriterPhase::aborted && writer.error() == WriterError::overflow,
          "writer finishes aborted as overflow");
    check(staging.status().phase == StagingPhase::aborted && staging.status().dropped == 1,
          "staging aborts and drops only the staged, undelivered block");
    check(take.status().phase == CoordinatorPhase::failed &&
              take.status().error == CoordinatorError::overflow,
          "coordinator fails as overflow, never complete");
    check(programme.seals.size() == 1 && programme.seals[0] == 4 &&
              host.seals.size() == 1 && host.seals[0] == 4,
          "both sinks seal exactly once to the delivered 4-frame prefix");
    check(!assembler->stop().ok && assembler->status().phase == AssemblerPhase::failed,
          "failed assembler refuses revival through stop");
}

void writerAbortAndDrainAcceptRefusalAcksProducer() {
    // A writer-side abort or drain can close staging while the
    // assembler still believes it is open. The producer's next
    // accept() is refused; it must also record the producer quiesce
    // so the writer's handshake completes instead of waiting forever
    // for an acknowledgement that never reaches staging.
    {
        RecordingSink programme, host;
        MultiTrackTakeCoordinator take(2);
        MultiTrackStaging staging(4, 2, 2, 8);
        const TakeTicket ticket =
            runProgrammeHost(take, staging, programme, host, "assembler-writer-abort-accept");
        auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());
        StagingWriterAdapter writer(staging, take);
        check(writer.bind(ticket), "abort fixture writer binds");

        const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
        const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
        const auto p2 = pattern(4, 2, 0x55), h2 = pattern(4, 2, 0xAB);
        check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok,
              "abort fixture interval 0 Programme");
        check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed,
              "abort fixture interval 0 commits");
        check(writer.pumpOnce().hadBlock, "abort fixture writer pumps the prefix");
        check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).ok,
              "abort fixture interval 1 Programme");
        check(assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4).committed,
              "abort fixture interval 1 staged");

        check(writer.requestAbort(StagingAbortReason::interrupted),
              "writer requests abort while the assembler is open");
        check(staging.status().phase == StagingPhase::aborting && !staging.status().producerQuiesced,
              "abort request alone does not acknowledge the producer");
        checkErr(assembler->accept(ticket, kDomain, TrackKind::Programme, p2, 8, 4),
                 AssemblerError::wrong_state,
                 "accept after writer abort request is refused");
        check(assembler->status().phase == AssemblerPhase::failed &&
                  assembler->status().presentTracks == 0,
              "refused accept fails the assembler closed and drops its pending partial");
        check(staging.status().producerQuiesced && staging.status().phase == StagingPhase::aborting &&
                  staging.status().pending == 1 && staging.status().nextFrame == 8,
              "refused accept acks the abort without staging the rejected interval");
        check(writer.completeAbort().ok, "writer completes the abort through the accept ack");
        check(writer.phase() == WriterPhase::aborted &&
                  writer.error() == WriterError::interrupted,
              "writer records the frozen interrupted reason");
        check(staging.status().phase == StagingPhase::aborted && staging.status().dropped == 1,
              "only the previously staged block is dropped");
        check(take.status().phase == CoordinatorPhase::failed &&
                  take.status().error == CoordinatorError::interrupted &&
                  take.status().committedFrames == 4,
              "coordinator seals the delivered 4-frame prefix as interrupted");
        check(programme.appends.size() == 1 && programme.appends[0].bytes == p0 &&
                  host.appends.size() == 1 && host.appends[0].bytes == h0,
              "rejected interval 2 never enters either sink");
        check(programme.seals.size() == 1 && programme.seals[0] == 4 &&
                  host.seals.size() == 1 && host.seals[0] == 4,
              "abort seals each sink once to the committed prefix");
        check(assembler->accept(ticket, kDomain, TrackKind::Host, h2, 8, 4).error ==
                  AssemblerError::wrong_state,
              "failed assembler stays closed after the refusal");
    }

    {
        RecordingSink programme, host;
        MultiTrackTakeCoordinator take(2);
        MultiTrackStaging staging(4, 2, 2, 8);
        const TakeTicket ticket =
            runProgrammeHost(take, staging, programme, host, "assembler-writer-drain-accept");
        auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());
        StagingWriterAdapter writer(staging, take);
        check(writer.bind(ticket), "drain fixture writer binds");

        const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
        const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
        const auto p2 = pattern(4, 2, 0x55), h2 = pattern(4, 2, 0xAB);
        check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok &&
                  assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed,
              "drain fixture interval 0 commits");
        check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).ok &&
                  assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4).committed,
              "drain fixture interval 1 commits");
        check(assembler->accept(ticket, kDomain, TrackKind::Programme, p2, 8, 4).ok,
              "drain fixture interval 2 partial is pending");
        const WriterResult premature = writer.drainAndFinish();
        check(!premature.ok && premature.error == WriterError::wrong_state,
              "drain waits for the real producer ack after draining committed blocks");
        check(staging.status().phase == StagingPhase::draining && !staging.status().producerQuiesced &&
                  programme.appends.size() == 2 && host.appends.size() == 2 &&
                  programme.seals.empty() && host.seals.empty(),
              "committed blocks are delivered but not sealed before the ack");
        checkErr(assembler->accept(ticket, kDomain, TrackKind::Host, h2, 8, 4),
                 AssemblerError::wrong_state,
                 "accept under writer-side drain is refused and acks");
        check(assembler->status().phase == AssemblerPhase::failed &&
                  staging.status().producerQuiesced &&
                  staging.status().phase == StagingPhase::draining &&
                  staging.status().pending == 0 && staging.status().nextFrame == 8,
              "refusal acks the drain; the partial interval was never staged");
        check(writer.drainAndFinish().ok,
              "writer retries the drain after the accept ack and finishes");
        check(writer.phase() == WriterPhase::finished &&
                  take.status().phase == CoordinatorPhase::complete &&
                  take.status().committedFrames == 8,
              "coordinator completes to the two committed blocks only");
        check(programme.appends.size() == 2 && programme.appends[0].bytes == p0 &&
                  programme.appends[1].bytes == p1 && host.appends.size() == 2 &&
                  host.appends[0].bytes == h0 && host.appends[1].bytes == h1,
              "only intervals 0 and 1 reach the sinks");
        check(programme.seals.size() == 1 && programme.seals[0] == 8 &&
                  host.seals.size() == 1 && host.seals[0] == 8,
              "finished drain seals each sink once to 8 frames");
    }
}

void stopDiscardsPartialAndAcksProducerDrainOnly() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-stop");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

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
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-abort");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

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
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-bind-bad");

    auto unreviewed = programmeHost();
    unreviewed[1].reviewed = false;
    const std::array<TakeTrack, 2> duplicate = {TakeTrack::reviewedTrack(TrackKind::Host),
                                                TakeTrack::reviewedTrack(TrackKind::Host)};
    const std::array<TakeTrack, 2> unknown = {TakeTrack::reviewedTrack(TrackKind::Programme),
                                              TakeTrack{static_cast<TrackKind>(99), true}};
    // The same kinds, reviewed, right size -- but swapped. Only the
    // coordinator plan order can reject this; staging ticket and
    // roster count cannot.
    const std::array<TakeTrack, 2> swapped = {TakeTrack::reviewedTrack(TrackKind::Host),
                                              TakeTrack::reviewedTrack(TrackKind::Programme)};
    SameClockStemAssembler assembler(staging, take, 2, 4);
    check(!assembler.bind(1, ticket, kDomain, unreviewed), "unreviewed track refused");
    check(!assembler.bind(1, ticket, kDomain, programmeHostGuest()), "roster larger than staging refused");
    check(!assembler.bind(1, ticket, kDomain, duplicate), "duplicate kind refused");
    check(!assembler.bind(1, ticket, kDomain, unknown), "unknown kind refused");
    check(!assembler.bind(1, ticket, kDomain, swapped), "swapped Programme/Host roster refused");
    check(!assembler.bind(1, ticket, ClockDomain{0, true}, programmeHost()), "domain id 0 refused");
    check(!assembler.bind(1, ticket, ClockDomain{42, false}, programmeHost()), "untrusted domain refused");
    check(!assembler.bind(1, TakeTicket{ticket.generation, ticket.serial + 1, ticket.issuer},
                          kDomain, programmeHost()),
          "wrong serial refused");
    check(!assembler.bind(1, TakeTicket{ticket.generation, ticket.serial, ticket.issuer + 1},
                          kDomain, programmeHost()),
          "foreign issuer refused");
    check(!assembler.bind(2, ticket, kDomain, programmeHost()), "generation coordinator has not issued refused");
    check(assembler.status().phase == AssemblerPhase::idle, "failed binds leave the assembler idle");
    check(assembler.bind(1, ticket, kDomain, programmeHost()), "valid bind succeeds after failures");
}

void bindRejectsCoordinatorNotRunningAndNonFreshStaging() {
    // Coordinator armed but never begun: staging bound to a
    // fabricated ticket must not authorize anything.
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, programmeHost(),
                              "assembler-not-running", 1}).ok, "arm only");
    check(staging.start(1, TakeTicket{1, 1, 12345}), "staging bound to a fabricated ticket");
    SameClockStemAssembler assembler(staging, take, 2, 4);
    check(!assembler.bind(1, TakeTicket{1, 1, 12345}, kDomain, programmeHost()),
          "non-running coordinator refuses bind");
    check(assembler.status().phase == AssemblerPhase::idle, "refused bind leaves assembler idle");

    // Staging already enqueued a block (nextFrame != 0): not a
    // fresh take, even though ticket and roster are exact.
    RecordingSink programme2, host2;
    MultiTrackTakeCoordinator take2(2);
    MultiTrackStaging staging2(4, 2, 2, 8);
    const TakeTicket ticket2 = runProgrammeHost(take2, staging2, programme2, host2, "assembler-nonfresh");
    const auto p = pattern(4, 2, 0x11), h = pattern(4, 2, 0x77);
    const std::array<bool, 2> unmuted{false, false};
    check(staging2.tryEnqueue(ticket2, framesOf({&p, &h}), 4, 0, unmuted) == StagingError::none,
          "direct enqueue advances nextFrame");
    SameClockStemAssembler assembler2(staging2, take2, 2, 4);
    check(!assembler2.bind(1, ticket2, kDomain, programmeHost()), "non-fresh staging (nextFrame != 0) refused");
    check(assembler2.status().phase == AssemblerPhase::idle, "non-fresh refusal leaves assembler idle");
}

void bindAllocationFailureFailsClosed() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    // Long destination: the CoordinatorStatus plan copy must heap-
    // allocate, so arming the probe makes status() throw.
    const TakeTicket ticket =
        runProgrammeHost(take, staging, programme, host, "assembler-alloc-failure-probe");
    SameClockStemAssembler assembler(staging, take, 2, 4);
    g_allocationProbe.failNext = true;
    check(!assembler.bind(1, ticket, kDomain, programmeHost()),
          "allocation failure during CoordinatorStatus query fails closed");
    check(!g_allocationProbe.failNext, "probe was consumed by the failing allocation");
    check(assembler.status().phase == AssemblerPhase::idle, "allocation failure leaves assembler idle");
    check(staging.status().phase == StagingPhase::open && staging.status().pending == 0,
          "allocation failure touched no staging state");
    check(assembler.bind(1, ticket, kDomain, programmeHost()), "bind succeeds once allocation is available");
}

// A generation-1 assembler retained open while staging is
// legitimately closed and re-bound to a generation-2 take. The
// old object must fail closed without ever touching the new ring.
struct RebindFixture {
    RecordingSink programme, host, programme2, host2;
    MultiTrackTakeCoordinator take;
    MultiTrackStaging staging;
    std::unique_ptr<SameClockStemAssembler> oldAssembler;
    TakeTicket ticket1{};
    TakeTicket ticket2{};
    RebindFixture() : take(2), staging(4, 2, 2, 8) {}
};

void setupRebindFixture(RebindFixture& fixture, std::string_view destination1,
                        std::string_view destination2) {
    fixture.ticket1 = runProgrammeHost(fixture.take, fixture.staging, fixture.programme,
                                       fixture.host, destination1, 1);
    fixture.oldAssembler = boundAssembler(fixture.staging, fixture.take, 2, 4, fixture.ticket1,
                                          programmeHost());
    check(fixture.oldAssembler->accept(fixture.ticket1, kDomain, TrackKind::Programme,
                                       pattern(4, 2, 0x11), 0, 4).ok,
          "old assembler holds a pending partial");
    // Legitimate close of the generation-1 ring without the old
    // assembler: direct producer quiesce on the empty ring.
    check(fixture.staging.stopDrain(), "legitimate close of generation-1 staging");
    check(fixture.staging.status().phase == StagingPhase::closed, "generation-1 staging closed");
    check(fixture.take.stop().ok, "coordinator reset for generation 2");
    fixture.ticket2 = runProgrammeHost(fixture.take, fixture.staging, fixture.programme2,
                                       fixture.host2, destination2, 2);
    check(fixture.oldAssembler->status().phase == AssemblerPhase::open,
          "old assembler retained open -- the hazard under test");
    check(fixture.staging.status().phase == StagingPhase::open &&
              !fixture.staging.status().producerQuiesced && fixture.staging.status().nextFrame == 0,
          "generation-2 staging fresh and unquiesced");
}

void newAssemblerStillWorks(RebindFixture& fixture) {
    auto fresh = boundAssembler(fixture.staging, fixture.take, 2, 4, fixture.ticket2, programmeHost());
    const auto p = pattern(4, 2, 0x22), h = pattern(4, 2, 0x88);
    check(fresh->accept(fixture.ticket2, kDomain, TrackKind::Host, h, 0, 4).ok, "new Host stored");
    check(fresh->accept(fixture.ticket2, kDomain, TrackKind::Programme, p, 0, 4).committed,
          "new interval commits after old object misbehaved");
    StagedBlockView view;
    check(fixture.staging.tryDequeue(view) && toVec(view.tracks[0]) == p &&
              toVec(view.tracks[1]) == h,
          "new block in plan order with new payloads");
}

void oldStopDoesNotQuiesceNewTake() {
    RebindFixture fixture;
    setupRebindFixture(fixture, "rebind-stop-1", "rebind-stop-2");
    const auto stopped = fixture.oldAssembler->stop();
    check(!stopped.ok && stopped.error == AssemblerError::stale_ticket,
          "old stop fails closed with stale_ticket");
    check(fixture.oldAssembler->status().phase == AssemblerPhase::failed, "old assembler invalidated");
    check(fixture.staging.status().phase == StagingPhase::open &&
              !fixture.staging.status().producerQuiesced && fixture.staging.status().pending == 0,
          "old stop did not quiesce or close the new take");
    newAssemblerStillWorks(fixture);
}

void oldAbortDoesNotQuiesceNewTake() {
    RebindFixture fixture;
    setupRebindFixture(fixture, "rebind-abort-1", "rebind-abort-2");
    const auto aborted = fixture.oldAssembler->abort();
    check(!aborted.ok && aborted.error == AssemblerError::stale_ticket,
          "old abort fails closed with stale_ticket, not abort_pending");
    check(fixture.oldAssembler->status().phase == AssemblerPhase::failed, "old assembler invalidated");
    check(fixture.staging.status().phase == StagingPhase::open &&
              !fixture.staging.status().producerQuiesced && fixture.staging.status().pending == 0,
          "old abort did not producerStop the new take");
    newAssemblerStillWorks(fixture);
}

void oldAcceptDoesNotCopyIntoNewTake() {
    RebindFixture fixture;
    setupRebindFixture(fixture, "rebind-accept-1", "rebind-accept-2");
    const auto rejected = fixture.oldAssembler->accept(fixture.ticket1, kDomain, TrackKind::Host,
                                                       pattern(4, 2, 0x77), 0, 4);
    check(!rejected.ok && rejected.error == AssemblerError::stale_ticket,
          "old accept against re-bound staging fails closed");
    checkEq(fixture.oldAssembler->status().presentTracks, 1,
          "old pending partial not mutated by the rejected accept");
    check(fixture.staging.status().phase == StagingPhase::open &&
              !fixture.staging.status().producerQuiesced && fixture.staging.status().nextFrame == 0 &&
              fixture.staging.status().pending == 0,
          "old accept enqueued nothing into the new take");
    newAssemblerStillWorks(fixture);
}

void newAssemblerPartialStopOnlyTruncatesCompletedIntervals() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    const TakeTicket ticket = runProgrammeHost(take, staging, programme, host, "assembler-partial-stop");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77), p1 = pattern(4, 2, 0x33);
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).ok, "interval 0 Programme");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed, "interval 0 committed");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).ok, "interval 1 partial only");

    const auto stopped = assembler->stop();
    check(stopped.ok, "current-generation stop gives a real producer ack");
    check(staging.status().phase == StagingPhase::draining && staging.status().producerQuiesced,
          "staging draining with the current producer's ack");
    checkEq(staging.status().pending, 1, "only the completed interval remains staged");
    StagedBlockView view;
    check(staging.tryDequeue(view) && view.firstFrame == 0 && toVec(view.tracks[0]) == p0 &&
              toVec(view.tracks[1]) == h0,
          "the sole drainable block is the completed interval 0");
    check(!staging.tryDequeue(view) && staging.status().phase == StagingPhase::closed,
          "partial interval 1 never appears; ring closes");
}

void threeTrackAssemblerThroughWriterFinishes() {
    RecordingSink programme, host, guest;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 3, 2, 8);
    const TakeTicket ticket = runProgrammeHostGuest(take, staging, programme, host, guest, "assembler-writer-3");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHostGuest());
    StagingWriterAdapter writer(staging, take);
    check(writer.bind(ticket), "writer binds the running three-track take");

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77), g0 = pattern(4, 2, 0xC3);
    check(!assembler->accept(ticket, kDomain, TrackKind::Guest, g0, 0, 4).committed, "interval 0 Guest first");
    check(!assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).committed, "interval 0 Programme");
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed, "interval 0 commits");
    check(writer.pumpOnce().hadBlock, "writer pumps interval 0");

    const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99), g1 = pattern(4, 2, 0xDD);
    check(assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4, true).ok, "interval 1 Host muted");
    check(assembler->accept(ticket, kDomain, TrackKind::Guest, g1, 4, 4).ok, "interval 1 Guest");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).committed,
          "interval 1 commits");
    check(assembler->stop().ok, "assembler stops with a real ack");
    check(writer.drainAndFinish().ok, "writer drains interval 1 and finishes");

    check(programme.appends.size() == 2 && programme.appends[0].bytes == p0 &&
              programme.appends[1].bytes == p1 && programme.appends[1].firstFrame == 4,
          "programme sink receives its own payloads in frame order");
    check(host.appends.size() == 2 && host.appends[0].bytes == h0 &&
              host.appends[1].bytes.size() == h1.size() && allZero(host.appends[1].bytes),
          "host muted only for interval 1");
    check(guest.appends.size() == 2 && guest.appends[0].bytes == g0 && guest.appends[1].bytes == g1,
          "guest sink receives its own payloads");
    check(programme.seals.size() == 1 && programme.seals[0] == 8 && host.seals.size() == 1 &&
              host.seals[0] == 8 && guest.seals.size() == 1 && guest.seals[0] == 8,
          "every sink sealed exactly once to the 8 completed frames");
    check(staging.status().phase == StagingPhase::closed &&
              take.status().phase == CoordinatorPhase::complete && take.status().committedFrames == 8,
          "real staging/writer path completes to 8 frames");
}

// Real two-thread boundary: one producer thread (the main test
// thread) and one writer thread, with a barrier-stalled in-memory
// sink. While the sink is deterministically blocked inside
// append(), the producer calls the real SameClockStemAssembler with
// strict intervals and the same ticket and must return from each
// bounded accept(); one full two-track interval is staged and a
// half interval stays pending. Releasing the barrier then drains
// the completed prefix and seals both sinks exactly once. No
// scheduling-latency or hard-realtime bound is claimed.
void threadedSinkStallKeepsProducerBoundedAndFinishes() {
    StallingRecordingSink programme;
    RecordingSink host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(2, 2, 2, 8);
    const TakeTicket ticket =
        runProgrammeHost(take, staging, programme, host, "assembler-thread-stall");
    auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());
    StagingWriterAdapter writer(staging, take);
    check(writer.bind(ticket), "threaded stall writer binds");

    const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
    const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
    const auto p2 = pattern(4, 2, 0x55);
    check(!assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).committed,
          "threaded stall block 0 Host first");
    check(assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).committed,
          "threaded stall block 0 commits before the writer starts");

    BoundedBarrier sinkEntered(2), sinkRelease(2);
    programme.stallEntered = &sinkEntered;
    programme.stallRelease = &sinkRelease;
    WriterResult pumped{};
    std::atomic<bool> writerReturned{false};
    std::thread writerThread([&] {
        pumped = writer.pumpOnce();
        writerReturned.store(true);
    });

    const bool entered = sinkEntered.arriveAndWait();
    // The writer is inside ProgrammeSink::append() and cannot return
    // until the producer reaches sinkRelease below.
    const AssemblerResult wrongRange =
        assembler->accept(ticket, kDomain, TrackKind::Host, h1, 8, 4);
    const AssemblerResult wrongTicket = assembler->accept(
        TakeTicket{ticket.generation, ticket.serial + 1, ticket.issuer},
        kDomain, TrackKind::Host, h1, 4, 4);
    const AssemblerResult halfOne =
        assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4);
    const AssemblerResult fullOne =
        assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4);
    const AssemblerResult halfTwo =
        assembler->accept(ticket, kDomain, TrackKind::Programme, p2, 8, 4);

    const bool sinkStillBlocked =
        entered && !programme.appendReturned.load() && programme.appends.empty() &&
        host.appends.empty() && programme.seals.empty() && host.seals.empty() &&
        !writerReturned.load();
    const StagingStatus blockedStaging = staging.status();
    const AssemblerStatus blockedAssembler = assembler->status();
    const bool release = sinkRelease.arriveAndWait();
    writerThread.join();

    check(release && !programme.stallTimedOut.load(),
          "threaded stall barrier released without timeout");
    check(sinkStillBlocked,
          "producer accept returns while the consumer sink is deterministically blocked");
    check(!wrongRange.ok && wrongRange.error == AssemblerError::wrong_frame_range &&
              !wrongRange.committed,
          "threaded stall rejects a skipped interval while the sink is blocked");
    check(!wrongTicket.ok && wrongTicket.error == AssemblerError::stale_ticket &&
              !wrongTicket.committed,
          "threaded stall rejects a foreign ticket while the sink is blocked");
    check(halfOne.ok && !halfOne.committed && fullOne.ok && fullOne.committed &&
              halfTwo.ok && !halfTwo.committed,
          "threaded stall accepts one complete two-track interval and one partial interval");
    check(blockedStaging.phase == StagingPhase::open && blockedStaging.pending == 1 &&
              blockedStaging.enqueued == 2 && blockedStaging.nextFrame == 8 &&
              !blockedStaging.overflowed,
          "blocked sink bounds staging to the completed interval; partial is not staged");
    check(blockedAssembler.phase == AssemblerPhase::open &&
              blockedAssembler.expectedFirstFrame == 8 &&
              blockedAssembler.presentTracks == 1,
          "blocked sink leaves strict interval and pending partial on the assembler");
    check(pumped.ok && pumped.hadBlock,
          "threaded writer completes the stalled block only after release");

    const AssemblerResult stopped = assembler->stop();
    check(stopped.ok, "threaded stall stop discards the partial and acks the producer");
    check(writer.drainAndFinish().ok, "threaded stall drains the completed prefix and finishes");
    check(writer.phase() == WriterPhase::finished &&
              take.status().phase == CoordinatorPhase::complete &&
              take.status().committedFrames == 8 &&
              staging.status().phase == StagingPhase::closed,
          "threaded stall completes only the two committed intervals");
    check(programme.appends.size() == 2 && programme.appends[0].bytes == p0 &&
              programme.appends[0].firstFrame == 0 && programme.appends[1].bytes == p1 &&
              programme.appends[1].firstFrame == 4,
          "Programme sink receives intervals 0 and 1; partial interval 2 never enters");
    check(host.appends.size() == 2 && host.appends[0].bytes == h0 &&
              host.appends[0].firstFrame == 0 && host.appends[1].bytes == h1 &&
              host.appends[1].firstFrame == 4,
          "Host sink receives intervals 0 and 1; wrong and partial chunks never enter");
    check(programme.seals.size() == 1 && programme.seals[0] == 8 &&
              host.seals.size() == 1 && host.seals[0] == 8,
          "threaded stall seals each sink exactly once to the common 8-frame prefix");
}

// Ring full and consumer-abort handshakes at the same two-thread
// boundary. Both cases use only synthetic patterns, an in-memory
// sink and bounded test barriers; every barrier is released and the
// waits time out rather than hang if an assertion fails.
void threadedRingFullAndConsumerAbortSynchronized() {
    {
        // Capacity one ring, sink stalled on block 0. The producer
        // fills the freed slot with interval 1, then interval 2 is
        // rejected as full while the sink is still blocked; the
        // rejected complete interval never enters staging or sinks
        // and the assembler records the producer quiesce so the
        // consumer's overflow abort handshake completes.
        StallingRecordingSink programme;
        RecordingSink host;
        MultiTrackTakeCoordinator take(2);
        MultiTrackStaging staging(1, 2, 2, 8);
        const TakeTicket ticket =
            runProgrammeHost(take, staging, programme, host, "assembler-thread-ring-full");
        auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());
        StagingWriterAdapter writer(staging, take);
        check(writer.bind(ticket), "threaded ring-full writer binds");

        const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
        const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
        const auto p2 = pattern(4, 2, 0x55), h2 = pattern(4, 2, 0xAB);
        check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).ok &&
                  assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).committed,
              "threaded ring-full block 0 staged before the writer starts");

        BoundedBarrier sinkEntered(2), sinkRelease(2);
        programme.stallEntered = &sinkEntered;
        programme.stallRelease = &sinkRelease;
        WriterResult pumped{};
        std::atomic<bool> writerReturned{false};
        std::thread writerThread([&] {
            pumped = writer.pumpOnce();
            writerReturned.store(true);
        });

        const bool entered = sinkEntered.arriveAndWait();
        const AssemblerResult halfOne =
            assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4);
        const AssemblerResult fullOne =
            assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4);
        const AssemblerResult halfTwo =
            assembler->accept(ticket, kDomain, TrackKind::Host, h2, 8, 4);
        const AssemblerResult fullTwo =
            assembler->accept(ticket, kDomain, TrackKind::Programme, p2, 8, 4);

        const bool sinkStillBlocked =
            entered && !programme.appendReturned.load() && programme.appends.empty() &&
            host.appends.empty() && programme.seals.empty() && host.seals.empty() &&
            !writerReturned.load();
        const StagingStatus blockedStaging = staging.status();
        const AssemblerStatus blockedAssembler = assembler->status();
        const bool release = sinkRelease.arriveAndWait();
        writerThread.join();

        check(release && !programme.stallTimedOut.load(),
              "threaded ring-full sink barrier released without timeout");
        check(sinkStillBlocked, "threaded ring-full sink stays blocked through the full rejection");
        check(halfOne.ok && !halfOne.committed && fullOne.ok && fullOne.committed,
              "threaded ring-full interval 1 fills the slot freed by the stalled consumer");
        check(halfTwo.ok && !halfTwo.committed && !fullTwo.ok &&
                  fullTwo.error == AssemblerError::staging_full && !fullTwo.committed,
              "threaded ring-full rejects interval 2 explicitly and drops its pending partial");
        check(blockedStaging.phase == StagingPhase::open && blockedStaging.overflowed &&
                  blockedStaging.overflowCount == 1 && blockedStaging.pending == 1 &&
                  blockedStaging.enqueued == 2 && blockedStaging.nextFrame == 8 &&
                  blockedStaging.producerQuiesced,
              "threaded ring-full keeps only interval 1 staged and acks producer quiesce");
        check(blockedAssembler.phase == AssemblerPhase::failed &&
                  blockedAssembler.presentTracks == 0 &&
                  blockedAssembler.expectedFirstFrame == 8,
              "threaded ring-full fails the assembler closed without advancing its interval");
        check(pumped.ok && pumped.hadBlock, "threaded ring-full releases block 0 intact");

        check(writer.requestAbort(StagingAbortReason::overflow),
              "threaded ring-full consumer requests overflow abort");
        check(writer.completeAbort().ok,
              "overflow abort completes through the assembler's recorded producer quiesce");
        check(writer.phase() == WriterPhase::aborted &&
                  writer.error() == WriterError::overflow,
              "threaded ring-full writer ends aborted as overflow");
        check(take.status().phase == CoordinatorPhase::failed &&
                  take.status().error == CoordinatorError::overflow &&
                  take.status().committedFrames == 4,
              "threaded ring-full coordinator seals the delivered 4-frame prefix as overflow");
        const StagingStatus finalStaging = staging.status();
        check(finalStaging.phase == StagingPhase::aborted && finalStaging.dropped == 1 &&
                  finalStaging.pending == 0 && finalStaging.enqueued == 2,
              "threaded ring-full abort drops only staged interval 1; rejected interval 2 never staged");
        check(programme.appends.size() == 1 && programme.appends[0].bytes == p0 &&
                  programme.appends[0].firstFrame == 0 && host.appends.size() == 1 &&
                  host.appends[0].bytes == h0 && host.appends[0].firstFrame == 0,
              "threaded ring-full sinks contain only delivered block 0");
        check(programme.seals.size() == 1 && programme.seals[0] == 4 &&
                  host.seals.size() == 1 && host.seals[0] == 4,
              "threaded ring-full seals each sink exactly once to the common prefix");
    }

    {
        // Consumer-side abort handshake synchronized with the live
        // producer: the writer delivers block 0, requests abort,
        // and completeAbort refuses until the producer's next
        // accept() observes aborting, refuses the chunk, drops its
        // partial and records the quiesce. Only then may the writer
        // seal the common prefix and fail the take as interrupted.
        RecordingSink programme, host;
        MultiTrackTakeCoordinator take(2);
        MultiTrackStaging staging(2, 2, 2, 8);
        const TakeTicket ticket =
            runProgrammeHost(take, staging, programme, host, "assembler-thread-abort-sync");
        auto assembler = boundAssembler(staging, take, 2, 4, ticket, programmeHost());
        StagingWriterAdapter writer(staging, take);
        check(writer.bind(ticket), "threaded abort-sync writer binds");

        const auto p0 = pattern(4, 2, 0x11), h0 = pattern(4, 2, 0x77);
        const auto p1 = pattern(4, 2, 0x33), h1 = pattern(4, 2, 0x99);
        const auto p2 = pattern(4, 2, 0x55), h2 = pattern(4, 2, 0xAB);
        check(assembler->accept(ticket, kDomain, TrackKind::Host, h0, 0, 4).ok &&
                  assembler->accept(ticket, kDomain, TrackKind::Programme, p0, 0, 4).committed,
              "threaded abort-sync block 0 commits");
        check(assembler->accept(ticket, kDomain, TrackKind::Host, h1, 4, 4).ok &&
                  assembler->accept(ticket, kDomain, TrackKind::Programme, p1, 4, 4).committed,
              "threaded abort-sync block 1 stages");
        check(assembler->accept(ticket, kDomain, TrackKind::Programme, p2, 8, 4).ok,
              "threaded abort-sync partial interval 2 is pending");

        BoundedBarrier abortRequested(2), producerAcked(2);
        WriterResult pumped{};
        WriterResult refusedComplete{};
        WriterResult finalComplete{};
        bool requestOk = false;
        bool firstBarrier = false;
        bool secondBarrier = false;
        std::thread writerThread([&] {
            pumped = writer.pumpOnce();
            requestOk = writer.requestAbort(StagingAbortReason::interrupted);
            refusedComplete = writer.completeAbort();
            firstBarrier = abortRequested.arriveAndWait();
            secondBarrier = producerAcked.arriveAndWait();
            if (secondBarrier) finalComplete = writer.completeAbort();
        });

        const bool first = abortRequested.arriveAndWait();
        const StagingStatus beforeAck = staging.status();
        const CoordinatorStatus coordBeforeAck = take.status();
        const AssemblerStatus assemblerBeforeAck = assembler->status();
        const bool noSealBeforeAck =
            programme.appends.size() == 1 && host.appends.size() == 1 &&
            programme.appends[0].bytes == p0 && host.appends[0].bytes == h0 &&
            programme.seals.empty() && host.seals.empty();
        const AssemblerResult refused =
            assembler->accept(ticket, kDomain, TrackKind::Host, h2, 8, 4);
        const StagingStatus afterRefusal = staging.status();
        const AssemblerStatus assemblerAfterRefusal = assembler->status();
        const bool noSinkOnRefusal =
            programme.appends.size() == 1 && host.appends.size() == 1 &&
            programme.seals.empty() && host.seals.empty();
        const bool second = producerAcked.arriveAndWait();
        writerThread.join();

        check(first && second, "threaded abort-sync barriers released without timeout");
        check(pumped.ok && pumped.hadBlock && requestOk,
              "threaded abort-sync writer delivers block 0 and requests abort");
        check(!refusedComplete.ok && refusedComplete.error == WriterError::wrong_state,
              "threaded abort-sync completeAbort refuses before the producer ack");
        check(beforeAck.phase == StagingPhase::aborting && beforeAck.abortRequested &&
                  beforeAck.abortReason.has_value() &&
                  *beforeAck.abortReason == StagingAbortReason::interrupted &&
                  !beforeAck.producerQuiesced && beforeAck.pending == 1 &&
                  beforeAck.enqueued == 2 && beforeAck.nextFrame == 8,
              "threaded abort-sync request holds pending block 1 and awaits the producer ack");
        check(coordBeforeAck.phase == CoordinatorPhase::running && noSealBeforeAck,
              "threaded abort-sync coordinator stays running without sealing before the ack");
        check(assemblerBeforeAck.phase == AssemblerPhase::open &&
                  assemblerBeforeAck.presentTracks == 1 &&
                  assemblerBeforeAck.expectedFirstFrame == 8,
              "threaded abort-sync assembler still holds the partial interval before refusal");
        check(!refused.ok && refused.error == AssemblerError::wrong_state && !refused.committed,
              "threaded abort-sync accept under the abort request is refused");
        check(afterRefusal.phase == StagingPhase::aborting && afterRefusal.producerQuiesced &&
                  afterRefusal.pending == 1 && afterRefusal.enqueued == 2 &&
                  afterRefusal.nextFrame == 8,
              "threaded abort-sync refusal acks the abort without staging the rejected chunk");
        check(assemblerAfterRefusal.phase == AssemblerPhase::failed &&
                  assemblerAfterRefusal.presentTracks == 0 &&
                  assemblerAfterRefusal.expectedFirstFrame == 8 && noSinkOnRefusal,
              "threaded abort-sync refusal drops the pending partial and writes no sink");
        check(finalComplete.ok &&
                  writer.phase() == WriterPhase::aborted &&
                  writer.error() == WriterError::interrupted,
              "threaded abort-sync completes only after the producer ack");
        const StagingStatus finalStaging = staging.status();
        check(finalStaging.phase == StagingPhase::aborted && finalStaging.dropped == 1 &&
                  finalStaging.enqueued == 2,
              "threaded abort-sync abort drops pending block 1; rejected interval 2 never staged");
        check(take.status().phase == CoordinatorPhase::failed &&
                  take.status().error == CoordinatorError::interrupted &&
                  take.status().committedFrames == 4,
              "threaded abort-sync coordinator seals the delivered 4-frame prefix as interrupted");
        check(programme.appends.size() == 1 && programme.appends[0].bytes == p0 &&
                  programme.appends[0].firstFrame == 0 && host.appends.size() == 1 &&
                  host.appends[0].bytes == h0 && host.appends[0].firstFrame == 0,
              "threaded abort-sync sinks contain only delivered block 0");
        check(programme.seals.size() == 1 && programme.seals[0] == 4 &&
                  host.seals.size() == 1 && host.seals[0] == 4,
              "threaded abort-sync seals each sink exactly once to the common prefix");
    }
}

void constructionBoundsThrow() {
    RecordingSink programme, host;
    MultiTrackTakeCoordinator take(2);
    MultiTrackStaging staging(4, 2, 2, 8);
    bool threw = false;
    try {
        SameClockStemAssembler bad(staging, take, 0, 4);
    } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "zero bytesPerFrame rejected at construction");
    threw = false;
    try {
        SameClockStemAssembler bad(staging, take, 4, 4);
    } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "bytesPerFrame not matching staging/coordinator rejected");
    threw = false;
    try {
        SameClockStemAssembler bad(staging, take, 2, 9);
    } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "period longer than staging block cap rejected");
    threw = false;
    try {
        SameClockStemAssembler bad(staging, take, 2, 0);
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
        stagingFullRecordsProducerQuiesceSoWriterCanAbort();
        writerAbortAndDrainAcceptRefusalAcksProducer();
        stopDiscardsPartialAndAcksProducerDrainOnly();
        abortReturnsFailureAndWriterCompletesTheHandshake();
        bindRejectsBadRostersDomainsAndTickets();
        bindRejectsCoordinatorNotRunningAndNonFreshStaging();
        bindAllocationFailureFailsClosed();
        oldStopDoesNotQuiesceNewTake();
        oldAbortDoesNotQuiesceNewTake();
        oldAcceptDoesNotCopyIntoNewTake();
        newAssemblerPartialStopOnlyTruncatesCompletedIntervals();
        threeTrackAssemblerThroughWriterFinishes();
        threadedSinkStallKeepsProducerBoundedAndFinishes();
        threadedRingFullAndConsumerAbortSynchronized();
        constructionBoundsThrow();
        std::cout << "multitrack_assembler: bounded same-clock stem assembly ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
