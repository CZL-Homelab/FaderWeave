// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for the test-only capture block producer.
// No devices, files, audio or recordings: deterministic in-memory
// frames, real MultiTrackStaging/MultiTrackTakeCoordinator/
// SameClockStemAssembler and in-memory mock sinks. Compile directly:
//   g++ -std=c++20 -pthread -Iapps/native tests/desktop/multitrack_capture_producer_tests.cpp apps/native/audio/multitrack.cpp -o multitrack_capture_producer_tests
#include "audio/multitrack_assembler.hpp"
#include "audio/multitrack_writer.hpp"
#include "multitrack_capture_seam.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace {
bool g_countAllocations = false;
std::size_t g_allocationCount = 0;
} // namespace

void* operator new(std::size_t size) {
    if (g_countAllocations) ++g_allocationCount;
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
using namespace fw::test;
using namespace fw::multitrack_assembler;
using namespace fw::multitrack_staging;
using namespace fw::multitrack_take;
using namespace fw::multitrack_writer;
using namespace fw::take_authorization;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct AppendRecord {
    std::vector<std::uint8_t> bytes;
    std::uint32_t firstFrame = 0;
};

class MemorySink : public MultiTrackSink {
public:
    std::vector<AppendRecord> appends;
    std::vector<std::uint32_t> seals;
    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        appends.push_back(
            AppendRecord{std::vector<std::uint8_t>(bytes.begin(), bytes.end()), firstFrame});
        return true;
    }
    bool seal(std::uint32_t committed) noexcept override {
        seals.push_back(committed);
        return true;
    }
};

// Tiny two-party deterministic barrier with a short finite deadlock
// guard. The timeout is only a safety release, never a timing threshold
// for any assertion; a timed-out barrier releases all waiters.
class ShortBarrier {
public:
    explicit ShortBarrier(std::size_t parties) : parties_(parties) {}
    ShortBarrier(const ShortBarrier&) = delete;
    ShortBarrier& operator=(const ShortBarrier&) = delete;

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
            const bool woke = cv_.wait_for(lock, std::chrono::seconds(2), [&] {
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

    bool timedOut() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return timedOut_;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::size_t parties_;
    std::size_t arrived_ = 0;
    std::uint64_t generation_ = 0;
    bool timedOut_ = false;
};

// MemorySink that stalls its first append at deterministic test barriers,
// before recording any bytes, to hold the real writer inside coordinator
// push without sharing sink state with the producer thread.
class StallingMemorySink final : public MemorySink {
public:
    ShortBarrier* stallEntered = nullptr;
    ShortBarrier* stallRelease = nullptr;
    std::atomic<bool> appendReturned{false};

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        if (stallPrimed_) {
            stallPrimed_ = false;
            if (stallEntered != nullptr) (void)stallEntered->arriveAndWait();
            if (stallRelease != nullptr) (void)stallRelease->arriveAndWait();
        }
        const bool result = MemorySink::append(bytes, firstFrame);
        appendReturned.store(true);
        return result;
    }

private:
    bool stallPrimed_ = true; // Touched only by the single writer thread.
};

bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t b) { return b == 0; });
}

std::array<TakeTrack, 3> programmeHostGuest() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host),
            TakeTrack::reviewedTrack(TrackKind::Guest)};
}

constexpr std::uint32_t kFrames = 4;
constexpr std::uint32_t kBytesPerFrame = 8;
const ClockDomain kDomain{77, true};

void fillSource(std::array<Frame, kFrames>& out, TrackKind kind, float base) {
    const float sign = kind == TrackKind::Host ? -1.0f : 1.0f;
    for (std::uint32_t i = 0; i < kFrames; ++i) {
        out[i] = Frame{sign * (base + 0.11f * static_cast<float>(i)),
                       -sign * (base * 0.5f + 0.07f * static_cast<float>(i))};
    }
}

TakeTicket startThreeTake(MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
                          MemorySink& programme, MemorySink& host, MemorySink& guest,
                          const char* destination, std::uint64_t generation) {
    const auto roster = programmeHostGuest();
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster, destination,
                              generation})
              .ok,
          "producer: reviewed three-track take arms");
    const std::array<SinkBinding, 3> bindings{{
        SinkBinding{TrackKind::Programme, &programme},
        SinkBinding{TrackKind::Host, &host},
        SinkBinding{TrackKind::Guest, &guest}}};
    check(take.bindSinks(bindings, destination, generation).ok,
          "producer: three mock sinks bind in plan order");
    const auto [beginResult, ticketOpt] = take.begin(generation);
    check(beginResult.ok && ticketOpt.has_value(), "producer: begin issues ticket");
    check(staging.start(generation, *ticketOpt), "producer: staging starts on ticket");
    return *ticketOpt;
}

template <typename Fn>
auto withoutAllocations(Fn&& fn) {
    g_allocationCount = 0;
    g_countAllocations = true;
    const auto result = fn();
    g_countAllocations = false;
    check(g_allocationCount == 0, "producer pushBlock performs no heap allocation");
    return result;
}

std::vector<std::uint8_t> packedExpected(const std::array<Frame, kFrames>& frames) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(kFrames) * kBytesPerFrame);
    const auto packed = packStereoFloat32LE(frames, bytes);
    check(packed.ok && packed.packedBytes == bytes.size(), "producer: expected pack succeeds");
    return bytes;
}

void validatesCompleteBatchBeforeAssemblerAndPreservesMute() {
    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(4, 3, kBytesPerFrame, kFrames);
    const TakeTicket ticket = startThreeTake(*take, *staging, *programme, *host, *guest,
                                             "capture-producer-main", 1);
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                              kBytesPerFrame, kFrames);
    auto producer = std::make_unique<SameClockSyntheticBlockProducer>(*assembler);
    const auto roster = programmeHostGuest();
    check(producer->bind(1, ticket, kDomain, roster), "producer: binds exact coordinator plan");
    check(!producer->bind(1, ticket, kDomain, roster),
          "producer: a second bind is refused without rebinding");
    check(producer->phase() == CaptureProducerPhase::open &&
              producer->expectedFirstFrame() == 0 && producer->framesPerBlock() == kFrames,
          "producer: bound state exposes the expected interval only");

    std::array<Frame, kFrames> pFrames{}, hFrames{}, gFrames{};
    fillSource(pFrames, TrackKind::Programme, 0.20f);
    fillSource(hFrames, TrackKind::Host, 0.25f);
    fillSource(gFrames, TrackKind::Guest, 0.30f);
    const std::array<CaptureTrackBlock, 3> goodBatch{{
        CaptureTrackBlock{TrackKind::Programme, pFrames},
        CaptureTrackBlock{TrackKind::Host, hFrames},
        CaptureTrackBlock{TrackKind::Guest, gFrames}}};

    const auto assertUntouched = [&](const char* message) {
        const auto assemblerStatus = assembler->status();
        const auto stagingStatus = staging->status();
        const auto takeStatus = take->status();
        check(assemblerStatus.phase == AssemblerPhase::open &&
                  assemblerStatus.presentTracks == 0 &&
                  assemblerStatus.expectedFirstFrame == 0 &&
                  assemblerStatus.lastError == AssemblerError::none &&
                  stagingStatus.phase == StagingPhase::open &&
                  stagingStatus.pending == 0 && stagingStatus.enqueued == 0 &&
                  stagingStatus.nextFrame == 0 && !stagingStatus.overflowed &&
                  takeStatus.acceptedFrames == 0 && takeStatus.committedFrames == 0 &&
                  programme->appends.empty() && host->appends.empty() &&
                  guest->appends.empty() && programme->seals.empty() &&
                  host->seals.empty() && guest->seals.empty() && producer->phase() ==
                      CaptureProducerPhase::open && producer->expectedFirstFrame() == 0,
              message);
    };

    auto pushWith = [&](std::span<const CaptureTrackBlock> batch, std::uint32_t firstFrame,
                        std::uint32_t count, std::span<const bool> muted, TakeTicket ticketArg,
                        ClockDomain domainArg) {
        return withoutAllocations([&] {
            return producer->pushBlock(ticketArg, domainArg, batch, firstFrame, count, muted);
        });
    };
    auto push = [&](std::span<const CaptureTrackBlock> batch, std::uint32_t firstFrame,
                    std::uint32_t count, std::span<const bool> muted = {}) {
        return pushWith(batch, firstFrame, count, muted, ticket, kDomain);
    };
    const auto expectReject = [&](CaptureBlockResult result, CaptureBlockError expected,
                                  const char* message) {
        check(!result.ok && !result.committed && result.error == expected &&
                  captureBlockErrorName(expected) != "none",
              message);
    };

    // Half a batch (missing Guest) is rejected before any chunk is stored.
    std::array<CaptureTrackBlock, 2> halfBatch{{goodBatch[0], goodBatch[1]}};
    expectReject(push(halfBatch, 0, kFrames), CaptureBlockError::roster_mismatch,
                 "producer: half batch (missing role) is rejected");
    assertUntouched("producer: half batch leaves assembler/staging/sinks unchanged");

    // Swapped and duplicated role order are rejected, never reordered silently.
    const std::array<CaptureTrackBlock, 3> swappedBatch{{
        goodBatch[1], goodBatch[0], goodBatch[2]}};
    expectReject(push(swappedBatch, 0, kFrames), CaptureBlockError::roster_mismatch,
                 "producer: swapped roster order is rejected");
    assertUntouched("producer: swapped roster leaves all state unchanged");
    const std::array<CaptureTrackBlock, 3> duplicateBatch{{
        goodBatch[0], goodBatch[0], goodBatch[2]}};
    const auto duplicateResult = push(duplicateBatch, 0, kFrames);
    expectReject(duplicateResult, CaptureBlockError::roster_mismatch,
                 "producer: duplicate role in batch is rejected");
    check(duplicateResult.trackIndex == 1, "producer: duplicate role reports the offending slot");
    assertUntouched("producer: duplicate role leaves all state unchanged");
    const std::array<CaptureTrackBlock, 3> duplicateView{{
        goodBatch[0], goodBatch[1], CaptureTrackBlock{TrackKind::Guest, pFrames}}};
    const auto duplicateViewResult = push(duplicateView, 0, kFrames);
    expectReject(duplicateViewResult, CaptureBlockError::duplicate_view,
                 "producer: duplicate source view under another role is rejected");
    check(duplicateViewResult.trackIndex == 2,
          "producer: duplicate source view reports the offending slot");
    assertUntouched("producer: duplicate source view leaves all state unchanged");
    const std::array<CaptureTrackBlock, 3> unknownBatch{{
        goodBatch[0], goodBatch[1],
        CaptureTrackBlock{static_cast<TrackKind>(99), gFrames}}};
    expectReject(push(unknownBatch, 0, kFrames), CaptureBlockError::roster_mismatch,
                 "producer: unknown role in batch is rejected");
    assertUntouched("producer: unknown role leaves all state unchanged");

    // Wrong span shape and wrong mute span shape.
    const std::array<CaptureTrackBlock, 3> shortSpan{{
        CaptureTrackBlock{TrackKind::Programme, std::span<const Frame>(pFrames.data(), kFrames - 1)},
        goodBatch[1], goodBatch[2]}};
    const auto shortSpanResult = push(shortSpan, 0, kFrames);
    expectReject(shortSpanResult, CaptureBlockError::bad_shape,
                 "producer: short per-track frame span is rejected");
    check(shortSpanResult.trackIndex == 0, "producer: bad shape reports its track");
    assertUntouched("producer: bad track shape leaves all state unchanged");
    const std::array<bool, 2> shortMutes{{false, true}};
    expectReject(push(goodBatch, 0, kFrames, shortMutes), CaptureBlockError::bad_shape,
                 "producer: mute span shorter than roster is rejected");
    assertUntouched("producer: bad mute shape leaves all state unchanged");

    // Wrong interval position/count, untrusted/wrong clock and wrong ticket.
    expectReject(push(goodBatch, kFrames, kFrames), CaptureBlockError::wrong_frame_range,
                 "producer: out-of-sequence firstFrame is rejected");
    assertUntouched("producer: wrong frame position leaves all state unchanged");
    const std::array<Frame, kFrames - 1> threeFramesP{}, threeFramesH{}, threeFramesG{};
    const std::array<CaptureTrackBlock, 3> threeFrameBatch{{
        CaptureTrackBlock{TrackKind::Programme, threeFramesP},
        CaptureTrackBlock{TrackKind::Host, threeFramesH},
        CaptureTrackBlock{TrackKind::Guest, threeFramesG}}};
    expectReject(push(threeFrameBatch, 0, kFrames - 1), CaptureBlockError::wrong_frame_range,
                 "producer: count differing from the fixed block period is rejected");
    assertUntouched("producer: wrong count leaves all state unchanged");
    expectReject(pushWith(goodBatch, 0, kFrames, {}, ticket, ClockDomain{77, false}),
                 CaptureBlockError::untrusted_clock_domain,
                 "producer: untrusted clock domain is rejected");
    assertUntouched("producer: untrusted domain leaves all state unchanged");
    expectReject(pushWith(goodBatch, 0, kFrames, {}, ticket, ClockDomain{78, true}),
                 CaptureBlockError::wrong_clock_domain,
                 "producer: different clock domain is rejected");
    assertUntouched("producer: wrong domain leaves all state unchanged");
    TakeTicket wrongTicket = ticket;
    ++wrongTicket.serial;
    expectReject(pushWith(goodBatch, 0, kFrames, {}, wrongTicket, kDomain),
                 CaptureBlockError::stale_ticket,
                 "producer: wrong ticket is rejected");
    assertUntouched("producer: wrong ticket leaves all state unchanged");

    // Non-finite sources are rejected before any assembler chunk is stored,
    // including a later sample on the right channel.
    auto badHost = hFrames;
    badHost[2].l = std::numeric_limits<float>::quiet_NaN();
    const std::array<CaptureTrackBlock, 3> nanBatch{{
        goodBatch[0], CaptureTrackBlock{TrackKind::Host, badHost}, goodBatch[2]}};
    const auto nanResult = push(nanBatch, 0, kFrames);
    expectReject(nanResult, CaptureBlockError::non_finite,
                 "producer: NaN source is rejected");
    check(nanResult.trackIndex == 1 && nanResult.frameIndex == 2 &&
              nanResult.channelIndex == 0,
          "producer: NaN reports exact track/frame/channel");
    assertUntouched("producer: NaN source leaves all state unchanged");
    badHost = hFrames;
    badHost[3].r = std::numeric_limits<float>::infinity();
    const std::array<CaptureTrackBlock, 3> infBatch{{
        goodBatch[0], CaptureTrackBlock{TrackKind::Host, badHost}, goodBatch[2]}};
    const auto infResult = push(infBatch, 0, kFrames);
    expectReject(infResult, CaptureBlockError::non_finite,
                 "producer: infinity source is rejected");
    check(infResult.trackIndex == 1 && infResult.frameIndex == 3 &&
              infResult.channelIndex == 1,
          "producer: infinity reports exact track/frame/channel");
    assertUntouched("producer: non-finite source leaves all state unchanged");

    // A bad last (Guest) track after two valid tracks must fail the whole
    // batch before any chunk is stored in the assembler.
    auto badGuest = gFrames;
    badGuest[1].r = std::numeric_limits<float>::quiet_NaN();
    const std::array<CaptureTrackBlock, 3> badLastBatch{{
        goodBatch[0], goodBatch[1],
        CaptureTrackBlock{TrackKind::Guest, badGuest}}};
    const auto badLastResult = push(badLastBatch, 0, kFrames);
    expectReject(badLastResult, CaptureBlockError::non_finite,
                 "producer: non-finite last track rejects the whole batch");
    check(badLastResult.trackIndex == 2 && badLastResult.frameIndex == 1 &&
              badLastResult.channelIndex == 1,
          "producer: bad last track reports its exact track/frame/channel");
    assertUntouched("producer: bad last track leaves assembler/staging/sinks untouched");

    // A valid batch with Host muted commits once through the real assembler;
    // it performs no allocation and writes no sink directly.
    const std::array<bool, 3> mutes{{false, true, false}};
    const auto first = push(goodBatch, 0, kFrames, mutes);
    check(first.ok && first.committed && first.error == CaptureBlockError::none,
          "producer: valid complete batch commits once");
    check(staging->status().pending == 1 && staging->status().enqueued == 1 &&
              staging->status().nextFrame == kFrames &&
              assembler->status().presentTracks == 0 &&
              assembler->status().expectedFirstFrame == kFrames &&
              producer->expectedFirstFrame() == kFrames,
          "producer: one complete interval is staged and pending state is clear");
    check(programme->appends.empty() && host->appends.empty() && guest->appends.empty(),
          "producer: commits to staging only, never directly to a sink");

    const auto expectedP = packedExpected(pFrames);
    const auto expectedH = packedExpected(hFrames);
    const auto expectedG = packedExpected(gFrames);
    check(expectedP != expectedH && expectedP != expectedG && expectedH != expectedG &&
              !allZero(expectedP) && !allZero(expectedH) && !allZero(expectedG),
          "producer: three source blocks are distinct and non-silent");

    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket), "producer: writer binds the same running take");
    check(writer.pumpOnce().ok, "producer: first interval pumps");
    check(programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1 && programme->appends[0].firstFrame == 0 &&
              host->appends[0].firstFrame == 0 && guest->appends[0].firstFrame == 0,
          "producer: first complete interval reaches all sinks at frame 0");
    check(programme->appends[0].bytes == expectedP && guest->appends[0].bytes == expectedG,
          "producer: unmuted tracks are bit-exact packed frames");
    check(host->appends[0].bytes.size() == expectedH.size() &&
              allZero(host->appends[0].bytes),
          "producer: muted Host is zero-filled at identical length");

    // Duplicate interval after the commit is rejected and does not disturb
    // the next valid interval.
    expectReject(push(goodBatch, 0, kFrames, mutes), CaptureBlockError::wrong_frame_range,
                 "producer: repeated interval after commit is rejected");
    check(staging->status().enqueued == 1 && staging->status().pending == 0 &&
              producer->expectedFirstFrame() == kFrames && programme->appends.size() == 1,
          "producer: duplicate interval leaves the committed take untouched");

    std::array<Frame, kFrames> pFrames2{}, hFrames2{}, gFrames2{};
    fillSource(pFrames2, TrackKind::Programme, 0.37f);
    fillSource(hFrames2, TrackKind::Host, 0.41f);
    fillSource(gFrames2, TrackKind::Guest, 0.47f);
    const std::array<CaptureTrackBlock, 3> batch2{{
        CaptureTrackBlock{TrackKind::Programme, pFrames2},
        CaptureTrackBlock{TrackKind::Host, hFrames2},
        CaptureTrackBlock{TrackKind::Guest, gFrames2}}};
    const std::array<bool, 3> unmuted{{false, false, false}};
    const auto second = push(batch2, kFrames, kFrames, unmuted);
    check(second.ok && second.committed && writer.pumpOnce().ok,
          "producer: next valid interval commits and pumps after rejections");

    const auto expectedP2 = packedExpected(pFrames2);
    const auto expectedH2 = packedExpected(hFrames2);
    const auto expectedG2 = packedExpected(gFrames2);
    check(programme->appends.size() == 2 && host->appends.size() == 2 &&
              guest->appends.size() == 2 && programme->appends[1].firstFrame == kFrames &&
              host->appends[1].firstFrame == kFrames && guest->appends[1].firstFrame == kFrames,
          "producer: second interval keeps the shared frame prefix");
    check(programme->appends[1].bytes == expectedP2 &&
              host->appends[1].bytes == expectedH2 &&
              guest->appends[1].bytes == expectedG2 && !allZero(host->appends[1].bytes),
          "producer: second interval is bit-exact and prior mute did not leak");

    const auto stopped = producer->stop();
    check(stopped.ok && producer->phase() == CaptureProducerPhase::stopped,
          "producer: stop forwards the real producer quiesce ack");
    expectReject(push(batch2, 2 * kFrames, kFrames, unmuted), CaptureBlockError::wrong_state,
                 "producer: push after stop is rejected");
    check(writer.drainAndFinish().ok && writer.phase() == WriterPhase::finished &&
              take->status().phase == CoordinatorPhase::complete &&
              take->status().committedFrames == 2 * kFrames,
          "producer: writer finishes the complete two-interval take");
    check(programme->seals.size() == 1 && host->seals.size() == 1 &&
              guest->seals.size() == 1 && programme->seals[0] == 2 * kFrames &&
              host->seals[0] == 2 * kFrames && guest->seals[0] == 2 * kFrames,
          "producer: every sink sealed once to the common 8-frame prefix");
}

void oldProducerCannotPolluteNewTake() {
    auto p1 = std::make_unique<MemorySink>();
    auto h1 = std::make_unique<MemorySink>();
    auto g1 = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(4, 3, kBytesPerFrame, kFrames);
    const auto roster = programmeHostGuest();
    const TakeTicket ticket1 = startThreeTake(*take, *staging, *p1, *h1, *g1,
                                              "capture-producer-old", 1);
    auto assembler1 = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                               kBytesPerFrame, kFrames);
    auto producer1 = std::make_unique<SameClockSyntheticBlockProducer>(*assembler1);
    check(producer1->bind(1, ticket1, kDomain, roster), "old producer binds generation 1");

    std::array<Frame, kFrames> pFrames{}, hFrames{}, gFrames{};
    fillSource(pFrames, TrackKind::Programme, 0.20f);
    fillSource(hFrames, TrackKind::Host, 0.25f);
    fillSource(gFrames, TrackKind::Guest, 0.30f);
    const std::array<CaptureTrackBlock, 3> oldBatch{{
        CaptureTrackBlock{TrackKind::Programme, pFrames},
        CaptureTrackBlock{TrackKind::Host, hFrames},
        CaptureTrackBlock{TrackKind::Guest, gFrames}}};
    const auto oldFirst = producer1->pushBlock(ticket1, kDomain, oldBatch, 0, kFrames);
    check(oldFirst.ok && oldFirst.committed, "old producer commits generation 1 block");
    {
        StagingWriterAdapter oldWriter(*staging, *take);
        check(oldWriter.bind(ticket1) && oldWriter.pumpOnce().ok,
              "old writer pumps generation 1 block");
        // Producer ack without telling producer1, leaving it open while the
        // old take drains and completes.
        staging->producerStop();
        check(oldWriter.drainAndFinish().ok &&
                  take->status().phase == CoordinatorPhase::complete,
              "old take completes and staging closes");
    }
    check(p1->appends.size() == 1 && h1->appends.size() == 1 && g1->appends.size() == 1 &&
              p1->seals.size() == 1 && p1->seals[0] == kFrames,
          "old sink sealed the one-block prefix once");
    check(take->stop().ok && take->phase() == CoordinatorPhase::idle &&
              staging->status().phase == StagingPhase::closed,
          "old take resets to idle with closed staging");

    // New generation on the same staging/coordinator with fresh sinks.
    auto p2 = std::make_unique<MemorySink>();
    auto h2 = std::make_unique<MemorySink>();
    auto g2 = std::make_unique<MemorySink>();
    const TakeTicket ticket2 = startThreeTake(*take, *staging, *p2, *h2, *g2,
                                              "capture-producer-new", 2);
    check(ticket2.generation == 2 && ticket2.serial != ticket1.serial,
          "new take gets a fresh generation ticket");
    auto assembler2 = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                               kBytesPerFrame, kFrames);
    auto producer2 = std::make_unique<SameClockSyntheticBlockProducer>(*assembler2);
    check(producer2->bind(2, ticket2, kDomain, roster), "new producer binds generation 2");

    // Retained old producer still believes it is open; submitting its old
    // ticket for the next interval must fail closed and leave generation 2
    // staging/sinks/assembler untouched.
    std::array<Frame, kFrames> pOld2{}, hOld2{}, gOld2{};
    fillSource(pOld2, TrackKind::Programme, 0.60f);
    fillSource(hOld2, TrackKind::Host, 0.65f);
    fillSource(gOld2, TrackKind::Guest, 0.70f);
    const std::array<CaptureTrackBlock, 3> staleBatch{{
        CaptureTrackBlock{TrackKind::Programme, pOld2},
        CaptureTrackBlock{TrackKind::Host, hOld2},
        CaptureTrackBlock{TrackKind::Guest, gOld2}}};
    const auto stale = producer1->pushBlock(ticket1, kDomain, staleBatch, kFrames, kFrames);
    check(!stale.ok && stale.error == CaptureBlockError::stale_ticket &&
              producer1->phase() == CaptureProducerPhase::failed,
          "stale old producer is refused and fails closed");
    check(staging->status().pending == 0 && staging->status().enqueued == 0 &&
              staging->status().nextFrame == 0 && p2->appends.empty() &&
              h2->appends.empty() && g2->appends.empty() &&
              assembler2->status().presentTracks == 0 &&
              assembler2->status().expectedFirstFrame == 0,
          "stale producer writes nothing into the new take");

    // New producer works normally after the stale attempt.
    std::array<Frame, kFrames> pNew{}, hNew{}, gNew{};
    fillSource(pNew, TrackKind::Programme, 0.80f);
    fillSource(hNew, TrackKind::Host, 0.85f);
    fillSource(gNew, TrackKind::Guest, 0.90f);
    const std::array<CaptureTrackBlock, 3> newBatch{{
        CaptureTrackBlock{TrackKind::Programme, pNew},
        CaptureTrackBlock{TrackKind::Host, hNew},
        CaptureTrackBlock{TrackKind::Guest, gNew}}};
    const auto fresh = producer2->pushBlock(ticket2, kDomain, newBatch, 0, kFrames);
    check(fresh.ok && fresh.committed, "new producer commits its own block");
    StagingWriterAdapter newWriter(*staging, *take);
    check(newWriter.bind(ticket2) && newWriter.pumpOnce().ok,
          "new writer pumps its own block");
    const auto expectedNewP = packedExpected(pNew);
    const auto expectedNewH = packedExpected(hNew);
    const auto expectedNewG = packedExpected(gNew);
    check(p2->appends.size() == 1 && h2->appends.size() == 1 && g2->appends.size() == 1 &&
              p2->appends[0].bytes == expectedNewP &&
              h2->appends[0].bytes == expectedNewH &&
              g2->appends[0].bytes == expectedNewG &&
              p2->appends[0].firstFrame == 0,
          "new sinks receive only the new take's bit-exact first block");
    check(p1->appends.size() == 1 && p1->seals.size() == 1,
          "old sinks are untouched by the new take");
    check(producer2->stop().ok && newWriter.drainAndFinish().ok &&
              take->status().phase == CoordinatorPhase::complete &&
              p2->seals.size() == 1 && p2->seals[0] == kFrames,
          "new take completes and seals only its own sinks");
}

void producerTransformPreservesFiniteExtremeBitsWithoutAllocation() {
    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(4, 3, kBytesPerFrame, kFrames);
    const TakeTicket ticket = startThreeTake(*take, *staging, *programme, *host, *guest,
                                             "capture-producer-extremes", 1);
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                              kBytesPerFrame, kFrames);
    auto producer = std::make_unique<SameClockSyntheticBlockProducer>(*assembler);
    const auto roster = programmeHostGuest();
    check(producer->bind(1, ticket, kDomain, roster), "producer-extremes: binds plan");

    constexpr std::array<std::uint32_t, 8> kBits{
        0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u,
        0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu};
    auto fromBits = [](std::uint32_t bits) { return std::bit_cast<float>(bits); };
    std::array<Frame, kFrames> pFrames{}, hFrames{}, gFrames{};
    for (std::size_t i = 0; i < kFrames; ++i) {
        pFrames[i] = Frame{fromBits(kBits[i * 2]), fromBits(kBits[i * 2 + 1])};
        hFrames[i] = Frame{fromBits(kBits[(i * 2 + 1) % kBits.size()]),
                           fromBits(kBits[(i * 2 + 2) % kBits.size()])};
        gFrames[i] = Frame{fromBits(kBits[(i * 2 + 3) % kBits.size()]),
                           fromBits(kBits[(i * 2 + 4) % kBits.size()])};
    }
    const std::array<CaptureTrackBlock, 3> batch{{
        CaptureTrackBlock{TrackKind::Programme, pFrames},
        CaptureTrackBlock{TrackKind::Host, hFrames},
        CaptureTrackBlock{TrackKind::Guest, gFrames}}};
    const auto pushed = withoutAllocations(
        [&] { return producer->pushBlock(ticket, kDomain, batch, 0, kFrames); });
    check(pushed.ok && pushed.committed,
          "producer-extremes: complete batch with finite extremes commits");

    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket) && writer.pumpOnce().ok,
          "producer-extremes: writer delivers the extreme-bit block");
    check(programme->appends.size() == 1 && programme->appends[0].bytes == packedExpected(pFrames) &&
              host->appends.size() == 1 && host->appends[0].bytes == packedExpected(hFrames) &&
              guest->appends.size() == 1 && guest->appends[0].bytes == packedExpected(gFrames),
          "producer-extremes: every finite extreme/subnormal/signed-zero stays bit-exact");
    const auto& out = programme->appends[0].bytes;
    check(out.size() == kFrames * kCaptureBytesPerFrame &&
              out[0] == 0x00 && out[1] == 0x00 && out[2] == 0x00 && out[3] == 0x00 &&
              out[4] == 0x00 && out[5] == 0x00 && out[6] == 0x00 && out[7] == 0x80,
          "producer-extremes: +0 and -0 bytes preserve the sign bit little-endian");
}

void staleProducerStopCannotQuiesceNewTake() {
    auto p1 = std::make_unique<MemorySink>();
    auto h1 = std::make_unique<MemorySink>();
    auto g1 = std::make_unique<MemorySink>();
    auto p2 = std::make_unique<MemorySink>();
    auto h2 = std::make_unique<MemorySink>();
    auto g2 = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(2, 3, kBytesPerFrame, kFrames);
    const auto roster = programmeHostGuest();
    const TakeTicket ticket1 = startThreeTake(*take, *staging, *p1, *h1, *g1,
                                              "capture-producer-stop-old", 1);
    auto assembler1 = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                               kBytesPerFrame, kFrames);
    auto producer1 = std::make_unique<SameClockSyntheticBlockProducer>(*assembler1);
    check(producer1->bind(1, ticket1, kDomain, roster), "stop-old: old producer binds");
    {
        StagingWriterAdapter oldWriter(*staging, *take);
        check(oldWriter.bind(ticket1), "stop-old: old writer binds");
        // Producer ack without telling producer1, leaving it open while the
        // zero-block old take drains and completes.
        staging->producerStop();
        check(oldWriter.drainAndFinish().ok &&
                  take->status().phase == CoordinatorPhase::complete &&
                  p1->seals.size() == 1 && h1->seals.size() == 1 && g1->seals.size() == 1 &&
                  p1->seals[0] == 0 && h1->seals[0] == 0 && g1->seals[0] == 0,
              "stop-old: old take completes and seals its empty prefix once");
    }
    check(take->stop().ok && take->phase() == CoordinatorPhase::idle,
          "stop-old: old take resets idle");

    const TakeTicket ticket2 = startThreeTake(*take, *staging, *p2, *h2, *g2,
                                              "capture-producer-stop-new", 2);
    auto assembler2 = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                               kBytesPerFrame, kFrames);
    auto producer2 = std::make_unique<SameClockSyntheticBlockProducer>(*assembler2);
    check(producer2->bind(2, ticket2, kDomain, roster), "stop-new: new producer binds");

    // A stale producer stop must fail through the ticket generation guard
    // and never quiesce or close the new take's ring.
    const auto staleStop = producer1->stop();
    const StagingStatus newStaging = staging->status();
    check(!staleStop.ok && staleStop.error == AssemblerError::stale_ticket &&
              !staleStop.committed &&
              producer1->phase() == CaptureProducerPhase::failed,
          "stop-old: stale producer stop maps stale_ticket and fails closed");
    check(newStaging.phase == StagingPhase::open && !newStaging.producerQuiesced &&
              newStaging.pending == 0 && newStaging.enqueued == 0 &&
              newStaging.nextFrame == 0 &&
              assembler2->status().phase == AssemblerPhase::open &&
              assembler2->status().presentTracks == 0 &&
              p2->appends.empty() && h2->appends.empty() && g2->appends.empty() &&
              p2->seals.empty() && h2->seals.empty() && g2->seals.empty(),
          "stop-old: stale stop leaves generation 2 staging/assembler/sinks untouched");

    std::array<Frame, kFrames> pFrames{}, hFrames{}, gFrames{};
    fillSource(pFrames, TrackKind::Programme, 0.31f);
    fillSource(hFrames, TrackKind::Host, 0.35f);
    fillSource(gFrames, TrackKind::Guest, 0.39f);
    const std::array<CaptureTrackBlock, 3> batch{{
        {TrackKind::Programme, pFrames}, {TrackKind::Host, hFrames},
        {TrackKind::Guest, gFrames}}};
    const auto fresh = producer2->pushBlock(ticket2, kDomain, batch, 0, kFrames);
    check(fresh.ok && fresh.committed && producer2->phase() == CaptureProducerPhase::open &&
              staging->status().pending == 1 && staging->status().enqueued == 1,
          "stop-new: new producer still commits normally after the stale stop");
}

void originBoundaryRejectionConsumesNoBlock() {
    constexpr std::uint32_t kNearMaxOrigin = 0xFFFFFFFCu;
    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(2, 3, kBytesPerFrame, kFrames);
    const TakeTicket ticket = startThreeTake(*take, *staging, *programme, *host, *guest,
                                             "capture-producer-origin-boundary", 1);
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                              kBytesPerFrame, kFrames);
    auto producer = std::make_unique<SameClockSyntheticBlockProducer>(*assembler);
    const auto roster = programmeHostGuest();
    check(!producer->setOriginFrame(kNearMaxOrigin),
          "origin-boundary: origin cannot be declared before bind");
    check(producer->bind(1, ticket, kDomain, roster), "origin-boundary: producer binds");
    const bool originSet = producer->setOriginFrame(kNearMaxOrigin);
    const bool duplicateOrigin = producer->setOriginFrame(kNearMaxOrigin);
    check(originSet && !duplicateOrigin,
          "origin-boundary: origin can be declared once before the first block");
    const CaptureFrameMapping firstMap =
        mapCaptureRelativeFrameRange(kNearMaxOrigin, 0, kFrames);
    check(firstMap.ok && firstMap.absoluteFirstFrame == kNearMaxOrigin &&
              firstMap.absoluteEndFrame == 0x100000000ULL,
          "origin-boundary: origin plus first 4-frame block fits uint32 end");

    std::array<Frame, kFrames> p0{}, h0{}, g0{}, p1{}, h1{}, g1{};
    fillSource(p0, TrackKind::Programme, 0.18f);
    fillSource(h0, TrackKind::Host, 0.22f);
    fillSource(g0, TrackKind::Guest, 0.26f);
    fillSource(p1, TrackKind::Programme, 0.58f);
    fillSource(h1, TrackKind::Host, 0.62f);
    fillSource(g1, TrackKind::Guest, 0.66f);
    const std::array<CaptureTrackBlock, 3> batch0{{
        {TrackKind::Programme, p0}, {TrackKind::Host, h0}, {TrackKind::Guest, g0}}};
    const std::array<CaptureTrackBlock, 3> batch1{{
        {TrackKind::Programme, p1}, {TrackKind::Host, h1}, {TrackKind::Guest, g1}}};
    const auto first = producer->pushBlock(ticket, kDomain, batch0, 0, kFrames);
    check(first.ok && first.committed, "origin-boundary: first block commits");
    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket) && writer.pumpOnce().ok,
          "origin-boundary: first block writes to mock sinks");
    const auto firstP = packedExpected(p0);
    const auto firstH = packedExpected(h0);
    const auto firstG = packedExpected(g0);
    check(programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1 &&
              programme->appends[0].bytes == firstP &&
              host->appends[0].bytes == firstH &&
              guest->appends[0].bytes == firstG,
          "origin-boundary: first committed block is exact in all sinks");

    const CaptureFrameMapping nextMap =
        mapCaptureRelativeFrameRange(kNearMaxOrigin, kFrames, kFrames);
    check(!nextMap.ok && nextMap.error == CaptureFrameMapError::absolute_overflow,
          "origin-boundary: next 4-frame block would cross the uint32 origin end");
    const auto rejected = producer->pushBlock(ticket, kDomain, batch1, kFrames, kFrames);
    check(!rejected.ok && !rejected.committed &&
              rejected.error == CaptureBlockError::absolute_range_overflow &&
              captureBlockErrorName(rejected.error) == "absolute_range_overflow",
          "origin-boundary: producer rejects the out-of-range block explicitly");
    check(producer->phase() == CaptureProducerPhase::open &&
              producer->expectedFirstFrame() == kFrames &&
              assembler->status().phase == AssemblerPhase::open &&
              assembler->status().presentTracks == 0 &&
              assembler->status().expectedFirstFrame == kFrames &&
              staging->status().phase == StagingPhase::open &&
              staging->status().pending == 0 && staging->status().enqueued == 1 &&
              staging->status().nextFrame == kFrames &&
              programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1 && programme->seals.empty() &&
              host->seals.empty() && guest->seals.empty(),
          "origin-boundary: boundary rejection consumes no block or sink write");
    check(producer->stop().ok && writer.drainAndFinish().ok &&
              take->status().phase == CoordinatorPhase::complete &&
              take->status().committedFrames == kFrames &&
              programme->seals.size() == 1 && host->seals.size() == 1 &&
              guest->seals.size() == 1 && programme->seals[0] == kFrames &&
              host->seals[0] == kFrames && guest->seals[0] == kFrames,
          "origin-boundary: the already committed 4-frame prefix still seals once");
}

void threadedProducerDrainRefusalKeepsCommittedPrefixOnce() {
    auto programme = std::make_unique<StallingMemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(2, 3, kBytesPerFrame, kFrames);
    const TakeTicket ticket = startThreeTake(*take, *staging, *programme, *host, *guest,
                                             "capture-producer-thread-drain", 1);
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                              kBytesPerFrame, kFrames);
    auto producer = std::make_unique<SameClockSyntheticBlockProducer>(*assembler);
    const auto roster = programmeHostGuest();
    check(producer->bind(1, ticket, kDomain, roster), "thread-drain: producer binds");
    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket), "thread-drain: writer binds");

    std::array<Frame, kFrames> p0{}, h0{}, g0{}, p1{}, h1{}, g1{};
    fillSource(p0, TrackKind::Programme, 0.20f);
    fillSource(h0, TrackKind::Host, 0.24f);
    fillSource(g0, TrackKind::Guest, 0.28f);
    fillSource(p1, TrackKind::Programme, 0.61f);
    fillSource(h1, TrackKind::Host, 0.65f);
    fillSource(g1, TrackKind::Guest, 0.69f);
    const std::array<CaptureTrackBlock, 3> batch0{{
        {TrackKind::Programme, p0}, {TrackKind::Host, h0}, {TrackKind::Guest, g0}}};
    const std::array<CaptureTrackBlock, 3> batch1{{
        {TrackKind::Programme, p1}, {TrackKind::Host, h1}, {TrackKind::Guest, g1}}};
    const std::array<bool, 3> unmuted{{false, false, false}};
    const auto first = producer->pushBlock(ticket, kDomain, batch0, 0, kFrames, unmuted);
    check(first.ok && first.committed, "thread-drain: block 0 commits to staging");

    ShortBarrier sinkEntered(2), sinkRelease(2);
    programme->stallEntered = &sinkEntered;
    programme->stallRelease = &sinkRelease;
    WriterResult writerResult{};
    std::thread writerThread([&] { writerResult = writer.drainAndFinish(); });

    const bool entered = sinkEntered.arriveAndWait();
    // The writer already moved staging to draining and is inside the
    // stalled sink append for block 0. A new whole batch must be refused
    // through the real assembler and acknowledge the producer quiesce.
    const CaptureBlockResult rejected =
        producer->pushBlock(ticket, kDomain, batch1, kFrames, kFrames, unmuted);
    const CaptureProducerPhase producerPhaseAfter = producer->phase();
    const std::uint32_t producerExpectedAfter = producer->expectedFirstFrame();
    const StagingStatus duringDrain = staging->status();
    const AssemblerStatus assemblerAfter = assembler->status();
    const bool sinksHeldOpen =
        programme->appends.empty() && host->appends.empty() && guest->appends.empty() &&
        programme->seals.empty() && host->seals.empty() && guest->seals.empty() &&
        take->status().phase == CoordinatorPhase::running;
    const bool released = sinkRelease.arriveAndWait();
    writerThread.join();
    check(entered && released && !sinkEntered.timedOut() && !sinkRelease.timedOut(),
          "thread-drain: barriers released without timeout");
    check(!rejected.ok && !rejected.committed &&
              rejected.error == CaptureBlockError::wrong_state &&
              captureBlockErrorName(rejected.error) == "wrong_state",
          "thread-drain: producer rejects the batch under writer drain through assembler mapping");
    check(producerPhaseAfter == CaptureProducerPhase::failed &&
              producerExpectedAfter == kFrames &&
              assemblerAfter.phase == AssemblerPhase::failed &&
              assemblerAfter.presentTracks == 0 &&
              assemblerAfter.expectedFirstFrame == kFrames,
          "thread-drain: refusal fails both producer state machines without advancing blocks");
    check(duringDrain.phase == StagingPhase::draining && duringDrain.producerQuiesced &&
              duringDrain.pending == 0 && duringDrain.enqueued == 1 &&
              duringDrain.nextFrame == kFrames,
          "thread-drain: rejected whole batch acks the drain and never enters staging");
    check(sinksHeldOpen,
          "thread-drain: no uncommitted interval or seal reaches any sink while stalled");
    check(writerResult.ok && writer.phase() == WriterPhase::finished &&
              take->status().phase == CoordinatorPhase::complete &&
              take->status().committedFrames == kFrames &&
              staging->status().phase == StagingPhase::closed &&
              staging->status().pending == 0 && staging->status().enqueued == 1,
          "thread-drain: only block 0 finishes the take after the refusal ack");
    check(programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1 &&
              programme->appends[0].bytes == packedExpected(p0) &&
              host->appends[0].bytes == packedExpected(h0) &&
              guest->appends[0].bytes == packedExpected(g0),
          "thread-drain: sinks carry only the committed block 0, never rejected block 1");
    check(programme->seals.size() == 1 && host->seals.size() == 1 &&
              guest->seals.size() == 1 && programme->seals[0] == kFrames &&
              host->seals[0] == kFrames && guest->seals[0] == kFrames,
          "thread-drain: each sink seals exactly once to the 4-frame prefix");
}

void threadedProducerAbortRefusalSealsOnlyCommittedPrefix() {
    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(2, 3, kBytesPerFrame, kFrames);
    const TakeTicket ticket = startThreeTake(*take, *staging, *programme, *host, *guest,
                                             "capture-producer-thread-abort", 1);
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                              kBytesPerFrame, kFrames);
    auto producer = std::make_unique<SameClockSyntheticBlockProducer>(*assembler);
    const auto roster = programmeHostGuest();
    check(producer->bind(1, ticket, kDomain, roster), "thread-abort: producer binds");
    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket), "thread-abort: writer binds");

    std::array<Frame, kFrames> p0{}, h0{}, g0{}, p1{}, h1{}, g1{};
    fillSource(p0, TrackKind::Programme, 0.21f);
    fillSource(h0, TrackKind::Host, 0.25f);
    fillSource(g0, TrackKind::Guest, 0.29f);
    fillSource(p1, TrackKind::Programme, 0.62f);
    fillSource(h1, TrackKind::Host, 0.66f);
    fillSource(g1, TrackKind::Guest, 0.70f);
    const std::array<CaptureTrackBlock, 3> batch0{{
        {TrackKind::Programme, p0}, {TrackKind::Host, h0}, {TrackKind::Guest, g0}}};
    const std::array<CaptureTrackBlock, 3> batch1{{
        {TrackKind::Programme, p1}, {TrackKind::Host, h1}, {TrackKind::Guest, g1}}};
    const std::array<bool, 3> unmuted{{false, false, false}};
    check(producer->pushBlock(ticket, kDomain, batch0, 0, kFrames, unmuted).committed,
          "thread-abort: block 0 commits to staging");

    ShortBarrier abortRequested(2), producerAcked(2);
    WriterResult pumped{};
    WriterResult complete{};
    bool requestOk = false;
    bool firstBarrier = false;
    bool secondBarrier = false;
    std::thread writerThread([&] {
        pumped = writer.pumpOnce();
        requestOk = writer.requestAbort(StagingAbortReason::interrupted);
        firstBarrier = abortRequested.arriveAndWait();
        secondBarrier = producerAcked.arriveAndWait();
        if (secondBarrier) complete = writer.completeAbort();
    });

    const bool first = abortRequested.arriveAndWait();
    const StagingStatus aborting = staging->status();
    const CoordinatorStatus coordBefore = take->status();
    const bool prefixBefore = programme->appends.size() == 1 && host->appends.size() == 1 &&
                              guest->appends.size() == 1 &&
                              programme->appends[0].bytes == packedExpected(p0) &&
                              programme->seals.empty() && host->seals.empty() &&
                              guest->seals.empty();
    const CaptureBlockResult rejected =
        producer->pushBlock(ticket, kDomain, batch1, kFrames, kFrames, unmuted);
    const CaptureProducerPhase producerPhaseAfter = producer->phase();
    const StagingStatus afterRefusal = staging->status();
    const AssemblerStatus assemblerAfter = assembler->status();
    const bool noSinkChange = programme->appends.size() == 1 &&
                              host->appends.size() == 1 && guest->appends.size() == 1 &&
                              programme->seals.empty() && host->seals.empty() &&
                              guest->seals.empty();
    const bool second = producerAcked.arriveAndWait();
    writerThread.join();

    check(first && second && !abortRequested.timedOut() && !producerAcked.timedOut(),
          "thread-abort: barriers released without timeout");
    check(pumped.ok && pumped.hadBlock && requestOk,
          "thread-abort: writer delivers block 0 then requests an active abort");
    check(aborting.phase == StagingPhase::aborting && aborting.abortRequested &&
              aborting.abortReason.has_value() &&
              *aborting.abortReason == StagingAbortReason::interrupted &&
              !aborting.producerQuiesced && aborting.pending == 0 &&
              aborting.enqueued == 1 && aborting.nextFrame == kFrames,
          "thread-abort: abort holds the ring until the producer actually quiesces");
    check(coordBefore.phase == CoordinatorPhase::running && prefixBefore,
          "thread-abort: coordinator stays running and only block 0 reached sinks");
    check(!rejected.ok && !rejected.committed &&
              rejected.error == CaptureBlockError::wrong_state &&
              producerPhaseAfter == CaptureProducerPhase::failed,
          "thread-abort: producer maps refusal under abort and fails closed");
    check(afterRefusal.phase == StagingPhase::aborting && afterRefusal.producerQuiesced &&
              afterRefusal.pending == 0 && afterRefusal.enqueued == 1 &&
              afterRefusal.nextFrame == kFrames &&
              assemblerAfter.phase == AssemblerPhase::failed &&
              assemblerAfter.presentTracks == 0 &&
              assemblerAfter.expectedFirstFrame == kFrames,
          "thread-abort: refusal acks the abort without staging the rejected batch");
    check(noSinkChange, "thread-abort: rejected interval writes nothing to any sink");
    check(complete.ok && writer.phase() == WriterPhase::aborted &&
              writer.error() == WriterError::interrupted,
          "thread-abort: writer completes the abort only after the producer ack");
    const StagingStatus finalStaging = staging->status();
    check(finalStaging.phase == StagingPhase::aborted && finalStaging.dropped == 0 &&
              finalStaging.pending == 0 && finalStaging.enqueued == 1,
          "thread-abort: staging aborts with no extra dropped or enqueued block");
    check(take->status().phase == CoordinatorPhase::failed &&
              take->status().error == CoordinatorError::interrupted &&
              take->status().committedFrames == kFrames,
          "thread-abort: coordinator seals the committed 4-frame prefix as interrupted");
    check(programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1 &&
              programme->seals.size() == 1 && host->seals.size() == 1 &&
              guest->seals.size() == 1 && programme->seals[0] == kFrames &&
              host->seals[0] == kFrames && guest->seals[0] == kFrames,
          "thread-abort: each sink holds block 0 and seals once to the 4-frame prefix");
}

void threadedProducerRingFullRefusalSealsOnlyDeliveredPrefix() {
    auto programme = std::make_unique<StallingMemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(1, 3, kBytesPerFrame, kFrames);
    const TakeTicket ticket = startThreeTake(*take, *staging, *programme, *host, *guest,
                                             "capture-producer-thread-full", 1);
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take,
                                                              kBytesPerFrame, kFrames);
    auto producer = std::make_unique<SameClockSyntheticBlockProducer>(*assembler);
    const auto roster = programmeHostGuest();
    check(producer->bind(1, ticket, kDomain, roster), "thread-full: producer binds");
    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket), "thread-full: writer binds");

    std::array<Frame, kFrames> p0{}, h0{}, g0{}, p1{}, h1{}, g1{}, p2{}, h2{}, g2{};
    fillSource(p0, TrackKind::Programme, 0.22f);
    fillSource(h0, TrackKind::Host, 0.26f);
    fillSource(g0, TrackKind::Guest, 0.30f);
    fillSource(p1, TrackKind::Programme, 0.52f);
    fillSource(h1, TrackKind::Host, 0.56f);
    fillSource(g1, TrackKind::Guest, 0.60f);
    fillSource(p2, TrackKind::Programme, 0.72f);
    fillSource(h2, TrackKind::Host, 0.76f);
    fillSource(g2, TrackKind::Guest, 0.80f);
    const std::array<CaptureTrackBlock, 3> batch0{{
        {TrackKind::Programme, p0}, {TrackKind::Host, h0}, {TrackKind::Guest, g0}}};
    const std::array<CaptureTrackBlock, 3> batch1{{
        {TrackKind::Programme, p1}, {TrackKind::Host, h1}, {TrackKind::Guest, g1}}};
    const std::array<CaptureTrackBlock, 3> batch2{{
        {TrackKind::Programme, p2}, {TrackKind::Host, h2}, {TrackKind::Guest, g2}}};
    const std::array<bool, 3> unmuted{{false, false, false}};
    check(producer->pushBlock(ticket, kDomain, batch0, 0, kFrames, unmuted).committed,
          "thread-full: block 0 commits to staging");

    ShortBarrier sinkEntered(2), sinkRelease(2);
    programme->stallEntered = &sinkEntered;
    programme->stallRelease = &sinkRelease;
    WriterResult pumped{};
    std::thread writerThread([&] { pumped = writer.pumpOnce(); });

    const bool entered = sinkEntered.arriveAndWait();
    // Deterministic barrier while the writer is actually stalled inside
    // the sink push: both the successful fill and the explicit full
    // rejection must complete bounded, allocation-free work on the
    // producer thread. No timing threshold is asserted and no hard
    // hard-realtime guarantee is claimed.
    const CaptureBlockResult second = withoutAllocations([&] {
        return producer->pushBlock(ticket, kDomain, batch1, kFrames, kFrames, unmuted);
    });
    const CaptureBlockResult full = withoutAllocations([&] {
        return producer->pushBlock(ticket, kDomain, batch2, 2 * kFrames, kFrames, unmuted);
    });
    const CaptureProducerPhase producerPhaseAfter = producer->phase();
    const std::uint32_t producerExpectedAfter = producer->expectedFirstFrame();
    const StagingStatus duringFull = staging->status();
    const AssemblerStatus assemblerAfter = assembler->status();
    const bool sinksHeldEmpty =
        programme->appends.empty() && host->appends.empty() && guest->appends.empty() &&
        programme->seals.empty() && host->seals.empty() && guest->seals.empty();
    const bool released = sinkRelease.arriveAndWait();
    writerThread.join();

    check(entered && released && !sinkEntered.timedOut() && !sinkRelease.timedOut(),
          "thread-full: barriers released without timeout");
    check(second.ok && second.committed, "thread-full: interval 1 fills the freed ring slot");
    check(!full.ok && !full.committed && full.error == CaptureBlockError::staging_full &&
              full.trackIndex == 2 && captureBlockErrorName(full.error) == "staging_full",
          "thread-full: producer maps a full ring to an explicit staging_full rejection");
    check(producerPhaseAfter == CaptureProducerPhase::failed &&
              producerExpectedAfter == 2 * kFrames &&
              assemblerAfter.phase == AssemblerPhase::failed &&
              assemblerAfter.presentTracks == 0 &&
              assemblerAfter.expectedFirstFrame == 2 * kFrames,
          "thread-full: full rejection fails closed without advancing interval state");
    check(duringFull.phase == StagingPhase::open && duringFull.overflowed &&
              duringFull.overflowCount == 1 && duringFull.pending == 1 &&
              duringFull.enqueued == 2 && duringFull.nextFrame == 2 * kFrames &&
              duringFull.producerQuiesced,
          "thread-full: only interval 1 is staged and the producer quiesce is recorded");
    check(sinksHeldEmpty, "thread-full: no sink write occurs while the delivered block is stalled");
    check(pumped.ok && pumped.hadBlock,
          "thread-full: stalled block 0 still releases after the full rejection");
    check(writer.requestAbort(StagingAbortReason::overflow) && writer.completeAbort().ok &&
              writer.phase() == WriterPhase::aborted &&
              writer.error() == WriterError::overflow,
          "thread-full: overflow abort completes through the producer quiesce ack");
    const StagingStatus finalStaging = staging->status();
    check(finalStaging.phase == StagingPhase::aborted && finalStaging.dropped == 1 &&
              finalStaging.pending == 0 && finalStaging.enqueued == 2 &&
              take->status().phase == CoordinatorPhase::failed &&
              take->status().error == CoordinatorError::overflow &&
              take->status().committedFrames == kFrames,
          "thread-full: abort drops only staged interval 1 and seals the 4-frame prefix");
    check(programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1 &&
              programme->appends[0].bytes == packedExpected(p0) &&
              host->appends[0].bytes == packedExpected(h0) &&
              guest->appends[0].bytes == packedExpected(g0) &&
              programme->seals.size() == 1 && host->seals.size() == 1 &&
              guest->seals.size() == 1 && programme->seals[0] == kFrames &&
              host->seals[0] == kFrames && guest->seals[0] == kFrames,
          "thread-full: sinks contain only delivered block 0 and seal exactly once");
}

} // namespace

int main() {
    try {
        validatesCompleteBatchBeforeAssemblerAndPreservesMute();
        producerTransformPreservesFiniteExtremeBitsWithoutAllocation();
        oldProducerCannotPolluteNewTake();
        staleProducerStopCannotQuiesceNewTake();
        originBoundaryRejectionConsumesNoBlock();
        threadedProducerDrainRefusalKeepsCommittedPrefixOnce();
        threadedProducerAbortRefusalSealsOnlyCommittedPrefix();
        threadedProducerRingFullRefusalSealsOnlyDeliveredPrefix();
    } catch (const std::exception& e) {
        std::cerr << "Failed: " << e.what() << '\n';
        return 1;
    }
    std::cout << "Multitrack capture producer passed (whole-batch role/shape/finite/frame validation "
                 "including bad last track, wrong ticket/clock/duplicate/half rejection, "
                 "zero-allocation bit-exact push, existing mute, no direct sink, stale producer "
                 "push/stop isolated from new take, WAV origin boundary rejection consuming no "
                 "block, threaded writer drain/abort/full refusal with exact error mapping and "
                 "one prefix seal).\n";
    return 0;
}
