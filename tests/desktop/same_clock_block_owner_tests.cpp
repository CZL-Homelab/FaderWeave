// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for the R&D one-callback block owner.
// No devices, files, permissions, audio or recordings: real fw::Mixer
// output blocks and synthetic metadata only. Compile directly:
//   g++ -std=c++20 -pthread -Iapps/native tests/desktop/same_clock_block_owner_tests.cpp \
//     apps/native/audio/mixer.cpp apps/native/audio/effects.cpp \
//     apps/native/audio/programme.cpp apps/native/audio/audition.cpp \
//     apps/native/audio/ambience.cpp apps/native/audio/short_ir.cpp \
//     apps/native/audio/true_peak.cpp apps/native/audio/multitrack.cpp \
//     -o same_clock_block_owner_tests
#include "audio/mixer.hpp"
#include "audio/multitrack_assembler.hpp"
#include "audio/multitrack_prepared_control.hpp"
#include "audio/multitrack_writer.hpp"
#include "audio/same_clock_block_owner.hpp"
#include "multitrack_capture_seam.hpp"
#include "multitrack_take_readback.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
bool g_countAllocations = false;
std::size_t g_allocationCount = 0;
bool g_failNextAllocation = false;
} // namespace

void* operator new(std::size_t size) {
    if (g_failNextAllocation) {
        g_failNextAllocation = false;
        throw std::bad_alloc();
    }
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
using namespace fw::block_owner;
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

// Deterministic two-party test barrier with a finite deadlock guard.
// The timeout is a safety release only, never a timing threshold or a
// hard-realtime claim.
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

// MemorySink that stalls its first append at deterministic barriers
// before recording any bytes, holding the real writer inside the
// coordinator push while the producer side is observed.
class StallingMemorySink final : public MemorySink {
public:
    ShortBarrier* stallEntered = nullptr;
    ShortBarrier* stallRelease = nullptr;

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        if (stallPrimed_) {
            stallPrimed_ = false;
            if (stallEntered != nullptr) (void)stallEntered->arriveAndWait();
            if (stallRelease != nullptr) (void)stallRelease->arriveAndWait();
        }
        return MemorySink::append(bytes, firstFrame);
    }

private:
    bool stallPrimed_ = true; // Touched only by the single writer thread.
};

std::array<TakeTrack, 2> programmeHost() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host)};
}

void fillPattern(std::array<Frame, period>& block, bool host, std::uint64_t base) {
    for (std::size_t i = 0; i < period; ++i) {
        const double t = static_cast<double>(base + i) / static_cast<double>(rate);
        if (host) {
            block[i] = {-0.22f + 0.08f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 440.0 * t + 2.0)),
                        -0.28f - 0.06f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 110.0 * t))};
        } else {
            block[i] = {0.30f + 0.10f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 220.0 * t)),
                        0.12f + 0.04f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 330.0 * t + 1.0))};
        }
    }
}

struct MixerBlocks {
    std::array<Frame, period> programme{};
    std::array<Frame, period> host{};
};

// Real two-output simulated Mixer: input 0 -> output 0 (Programme),
// input 1 -> output 1 (Host). No device or real audio is involved.
class TwoOutputMixer {
public:
    TwoOutputMixer() : mixer_(std::make_unique<Mixer>()) {
        Matrix m;
        m.inputs = 2;
        m.outputs = 2;
        m.sends[0][0] = {1, 1};
        m.sends[1][1] = {1, 1};
        mixer_->apply(m);
    }
    MixerBlocks tick(std::uint64_t base) {
        std::array<Frame, period> in0{}, in1{};
        fillPattern(in0, false, base);
        fillPattern(in1, true, base);
        mixer_->capture(0, in0);
        mixer_->capture(1, in1);
        MixerBlocks out;
        mixer_->render(0, out.programme);
        mixer_->render(1, out.host);
        return out;
    }
private:
    std::unique_ptr<Mixer> mixer_;
};

std::vector<std::uint8_t> pack(const std::array<Frame, period>& frames) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(period) * 8);
    const auto result = fw::test::packStereoFloat32LE(frames, bytes);
    check(result.ok && result.error == fw::test::FramePackError::none &&
              result.packedBytes == bytes.size(),
          "owner: Mixer output packs through the shared LE seam");
    return bytes;
}

// One callback = one complete coherent block from real simulated Mixer
// outputs. The owner delegates authorization to the existing assembler;
// complete output only commits once and reaches each sink bit-exactly.
void mixerCallbackSubmitsOneCompleteCoherentBlock() {
    auto mixer = std::make_unique<TwoOutputMixer>();
    for (std::uint64_t n = 0; n < 5; ++n) (void)mixer->tick(n * period);

    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(4, 2, 8, period);
    const auto roster = programmeHost();
    check(take->arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                               "owner-mixer-callback", 1})
              .ok,
          "owner: reviewed take arms");
    const std::array<SinkBinding, 2> bindings{{
        SinkBinding{TrackKind::Programme, programme.get()},
        SinkBinding{TrackKind::Host, host.get()}}};
    check(take->bindSinks(bindings, "owner-mixer-callback", 1).ok,
          "owner: mock sinks bind in plan order");
    const auto [beginResult, ticketOpt] = take->begin(1);
    check(beginResult.ok && ticketOpt.has_value(), "owner: begin issues ticket");
    const TakeTicket ticket = *ticketOpt;
    check(staging->start(1, ticket), "owner: staging starts on ticket");
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take, 8, period);
    auto owner = std::make_unique<SameClockBlockOwner>(*assembler);
    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket), "owner: writer binds the running take");
    const ClockDomain domain{61, true}; // Caller assertion only.
    check(owner->bind(1, ticket, domain, roster),
          "owner: binds through existing coordinator/staging authorization");
    check(owner->status().phase == OwnerPhase::open &&
              owner->status().expectedFirstFrame == 0 &&
              owner->expectedFirstFrame() == 0 &&
              owner->framesPerBlock() == period && owner->bytesPerFrame() == 8,
          "owner: open status starts at interval 0 with fixed geometry");

    const MixerBlocks r0 = mixer->tick(5 * period);
    const std::vector<std::uint8_t> p0 = pack(r0.programme);
    const std::vector<std::uint8_t> h0 = pack(r0.host);
    check(p0 != h0, "owner: the two Mixer outputs remain distinct");

    // Missing the Host output is not a coherent callback block: it is
    // refused before touching the assembler/staging, and a later retry
    // for the same interval still succeeds with the complete callback.
    const std::array<OutputBlock, 1> partial{{{TrackKind::Programme, p0}}};
    const OwnerResult missing = owner->submit(ticket, domain, partial, 0, period);
    check(!missing.ok && !missing.committed && missing.error == OwnerError::missing_track &&
              owner->status().phase == OwnerPhase::open &&
              owner->status().expectedFirstFrame == 0 &&
              staging->status().pending == 0 && staging->status().enqueued == 0 &&
              assembler->status().presentTracks == 0,
          "owner: incomplete callback stores and submits nothing");
    const std::array<OutputBlock, 2> callback0{{
        OutputBlock{TrackKind::Programme, p0},
        OutputBlock{TrackKind::Host, h0}}};
    const OwnerResult first = owner->submit(ticket, domain, callback0, 0, period);
    check(first.ok && first.committed && first.error == OwnerError::none &&
              owner->status().expectedFirstFrame == period &&
              staging->status().pending == 1 && staging->status().enqueued == 1 &&
              assembler->status().presentTracks == 0,
          "owner: one complete callback commits one coherent block");

    check(programme->appends.empty() && host->appends.empty(),
          "owner: submission stages only, never writes a sink directly");
    check(writer.pumpOnce().ok, "owner: writer pumps the committed callback block");
    check(programme->appends.size() == 1 && host->appends.size() == 1 &&
              programme->appends[0].bytes == p0 && host->appends[0].bytes == h0 &&
              programme->appends[0].firstFrame == 0 && host->appends[0].firstFrame == 0,
          "owner: each sink receives its own Mixer output block bit-exactly");

    const MixerBlocks r1 = mixer->tick(6 * period);
    const std::vector<std::uint8_t> p1 = pack(r1.programme);
    const std::vector<std::uint8_t> h1 = pack(r1.host);
    const std::array<OutputBlock, 2> callback1{{
        OutputBlock{TrackKind::Programme, p1},
        OutputBlock{TrackKind::Host, h1}}};
    const std::array<bool, 2> muteHost{{false, true}};
    const OwnerResult second =
        owner->submit(ticket, domain, callback1, period, period, muteHost);
    check(second.ok && second.committed && owner->expectedFirstFrame() == 2 * period &&
              writer.pumpOnce().ok,
          "owner: second coherent block commits and pumps at the shared prefix");
    check(programme->appends.size() == 2 && host->appends.size() == 2 &&
              programme->appends[1].bytes == p1 && programme->appends[1].firstFrame == period &&
              host->appends[1].bytes.size() == h1.size() &&
              std::all_of(host->appends[1].bytes.begin(), host->appends[1].bytes.end(),
                          [](std::uint8_t b) { return b == 0; }) &&
              host->appends[1].firstFrame == period,
          "owner: second block is bit-exact and Host mute only zero-fills Host");

    const AssemblerResult stopped = owner->stop();
    check(stopped.ok && owner->status().phase == OwnerPhase::stopped,
          "owner: stop forwards the real producer drain ack");
    check(writer.drainAndFinish().ok && writer.phase() == WriterPhase::finished &&
              take->status().phase == CoordinatorPhase::complete &&
              take->status().committedFrames == 2 * period &&
              programme->seals.size() == 1 && programme->seals[0] == 2 * period &&
              host->seals.size() == 1 && host->seals[0] == 2 * period,
          "owner: writer finishes the two-block take and seals once");
    const std::array<OutputBlock, 2> afterStop{{OutputBlock{TrackKind::Programme, p1},
                                                OutputBlock{TrackKind::Host, h1}}};
    const OwnerResult late = owner->submit(ticket, domain, afterStop, 2 * period, period);
    check(!late.ok && late.error == OwnerError::wrong_state && !late.committed,
          "owner: submit after stop is refused without mutating the take");
}


void structuralRejectionsPreserveRetryAndAcceptIndependentSilence() {
    constexpr std::uint32_t kFrames = 4;
    constexpr std::uint32_t kBytesPerFrame = 8;
    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
    auto staging = std::make_unique<MultiTrackStaging>(4, 2, kBytesPerFrame, kFrames);
    const auto roster = programmeHost();
    check(take->arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                               "owner-structural-validation", 1})
              .ok,
          "structural: reviewed two-track take arms");
    const std::array<SinkBinding, 2> bindings{{
        SinkBinding{TrackKind::Programme, programme.get()},
        SinkBinding{TrackKind::Host, host.get()}}};
    check(take->bindSinks(bindings, "owner-structural-validation", 1).ok,
          "structural: sinks bind in plan order");
    const auto [beginResult, ticketOpt] = take->begin(1);
    check(beginResult.ok && ticketOpt.has_value(), "structural: begin issues ticket");
    const TakeTicket ticket = *ticketOpt;
    check(staging->start(1, ticket), "structural: staging starts");
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take, kBytesPerFrame,
                                                              kFrames);
    SameClockBlockOwner owner(*assembler);
    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket), "structural: writer binds");
    const ClockDomain domain{71, true};
    check(owner.bind(1, ticket, domain, roster), "structural: owner binds");
    check(!owner.bind(1, ticket, domain, roster),
          "structural: a second bind is refused without rebinding");

    const auto makeBytes = [](std::uint8_t seed) {
        std::array<std::uint8_t, 4 * kBytesPerFrame> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i * 13));
        return bytes;
    };
    const auto p0 = makeBytes(0x11), h0 = makeBytes(0x77);
    const auto p1 = makeBytes(0x33), h1 = makeBytes(0x99);
    const auto g1 = makeBytes(0xC3);
    const auto asSpan = [](const auto& bytes) {
        return std::span<const std::uint8_t>(bytes.data(), bytes.size());
    };
    const std::array<OutputBlock, 2> block0{{
        OutputBlock{TrackKind::Programme, asSpan(p0)},
        OutputBlock{TrackKind::Host, asSpan(h0)}}};
    check(owner.submit(ticket, domain, block0, 0, kFrames).committed,
          "structural: a valid block commits before the failure-prefix checks");
    check(writer.pumpOnce().ok && programme->appends.size() == 1 && host->appends.size() == 1 &&
              programme->appends[0].bytes == std::vector<std::uint8_t>(p0.begin(), p0.end()) &&
              host->appends[0].bytes == std::vector<std::uint8_t>(h0.begin(), h0.end()),
          "structural: committed prefix reaches each sink with its own bytes");

    const auto expectStructuralReject = [&](std::span<const OutputBlock> outputs,
                                            std::uint32_t firstFrame, std::uint32_t count,
                                            OwnerError expected, std::size_t trackIndex,
                                            const char* message) {
        const OwnerResult result = owner.submit(ticket, domain, outputs, firstFrame, count);
        check(!result.ok && !result.committed && result.error == expected &&
                  result.trackIndex == trackIndex &&
                  ownerErrorName(expected) != "none",
              message);
        const OwnerStatus status = owner.status();
        const StagingStatus staged = staging->status();
        check(status.phase == OwnerPhase::open && status.expectedFirstFrame == kFrames &&
                  status.lastError == expected && staged.pending == 0 &&
                  staged.enqueued == 1 && staged.nextFrame == kFrames &&
                  assembler->status().phase == AssemblerPhase::open &&
                  assembler->status().presentTracks == 0 &&
                  programme->appends.size() == 1 && host->appends.size() == 1,
              "structural: rejected callback leaves prefix, partial and retry state intact");
    };

    // One extra track (3 views for a 2-track roster).
    const std::array<OutputBlock, 3> extra{{
        OutputBlock{TrackKind::Programme, asSpan(p1)},
        OutputBlock{TrackKind::Host, asSpan(h1)},
        OutputBlock{TrackKind::Guest, asSpan(g1)}}};
    expectStructuralReject(extra, kFrames, kFrames, OwnerError::extra_track, 2,
                           "structural: one extra track is reported explicitly");

    // One missing track (1 view for a 2-track roster).
    const std::array<OutputBlock, 1> missing{{
        OutputBlock{TrackKind::Programme, asSpan(p1)}}};
    expectStructuralReject(missing, kFrames, kFrames, OwnerError::missing_track, 1,
                           "structural: one missing track is reported explicitly");

    // Duplicate kind, different kind/order and unknown identifier.
    const std::array<OutputBlock, 2> duplicated{{
        OutputBlock{TrackKind::Programme, asSpan(p1)},
        OutputBlock{TrackKind::Programme, asSpan(h1)}}};
    expectStructuralReject(duplicated, kFrames, kFrames, OwnerError::duplicate_track, 1,
                           "structural: duplicate track identifier is rejected");
    const std::array<OutputBlock, 2> swapped{{
        OutputBlock{TrackKind::Host, asSpan(h1)},
        OutputBlock{TrackKind::Programme, asSpan(p1)}}};
    expectStructuralReject(swapped, kFrames, kFrames, OwnerError::order_mismatch, 0,
                           "structural: swapped track order is rejected");
    const std::array<OutputBlock, 2> unknown{{
        OutputBlock{TrackKind::Programme, asSpan(p1)},
        OutputBlock{static_cast<TrackKind>(99), asSpan(h1)}}};
    expectStructuralReject(unknown, kFrames, kFrames, OwnerError::unknown_kind, 1,
                           "structural: unknown track identifier is rejected");

    // Duplicate view: the same bytes handed to two tracks, and an
    // overlapping subspan, are both refused before any copy.
    const std::array<OutputBlock, 2> sameView{{
        OutputBlock{TrackKind::Programme, asSpan(p1)},
        OutputBlock{TrackKind::Host, asSpan(p1)}}};
    expectStructuralReject(sameView, kFrames, kFrames, OwnerError::duplicate_view, 1,
                           "structural: duplicate output view is rejected");
    std::array<std::uint8_t, 4 * kBytesPerFrame + 4> sharedBytes{};
    for (std::size_t i = 0; i < sharedBytes.size(); ++i)
        sharedBytes[i] = static_cast<std::uint8_t>(0x5A + i);
    const std::span<const std::uint8_t> overlapFirst(sharedBytes.data(), 4 * kBytesPerFrame);
    const std::span<const std::uint8_t> overlapSecond(sharedBytes.data() + 4, 4 * kBytesPerFrame);
    const std::array<OutputBlock, 2> overlapView{{
        OutputBlock{TrackKind::Programme, overlapFirst},
        OutputBlock{TrackKind::Host, overlapSecond}}};
    expectStructuralReject(overlapView, kFrames, kFrames, OwnerError::duplicate_view, 1,
                           "structural: overlapping output views are rejected");

    // Wrong length/count shape is rejected without consuming the interval.
    const std::span<const std::uint8_t> shortHost(h1.data(), h1.size() - 1);
    const std::array<OutputBlock, 2> shortView{{
        OutputBlock{TrackKind::Programme, asSpan(p1)},
        OutputBlock{TrackKind::Host, shortHost}}};
    expectStructuralReject(shortView, kFrames, kFrames, OwnerError::bad_shape, 1,
                           "structural: one short output view rejects the whole callback");
    expectStructuralReject(block0, 0, kFrames, OwnerError::late_block, 0,
                           "structural: replaying the committed interval is late");

    // Future retry for the same interval still commits once.
    const std::array<OutputBlock, 2> block1{{
        OutputBlock{TrackKind::Programme, asSpan(p1)},
        OutputBlock{TrackKind::Host, asSpan(h1)}}};
    const OwnerResult retry = owner.submit(ticket, domain, block1, kFrames, kFrames);
    check(retry.ok && retry.committed && owner.expectedFirstFrame() == 2 * kFrames &&
              staging->status().pending == 1 && staging->status().enqueued == 2 &&
              writer.pumpOnce().ok && programme->appends.size() == 2 &&
              host->appends.size() == 2 &&
              programme->appends[1].bytes == std::vector<std::uint8_t>(p1.begin(), p1.end()) &&
              host->appends[1].bytes == std::vector<std::uint8_t>(h1.begin(), h1.end()),
          "structural: a future retry commits the intended interval after all rejections");

    // Independent spans carrying equal legal digital silence (including
    // negative zero) are a valid callback; identical content is not an
    // alias when the storage is distinct.
    std::array<std::uint8_t, 4 * kBytesPerFrame> silentA{};
    for (std::size_t f = 0; f < kFrames; ++f) {
        silentA[f * 8 + 3] = 0x00; // +0.0f / +0.0f
        silentA[f * 8 + 7] = 0x80; // right -0.0f
    }
    const auto silentB = silentA;
    check(silentA.data() != silentB.data() &&
              std::equal(silentA.begin(), silentA.end(), silentB.begin()),
          "structural: silent fixtures are equal at distinct addresses");
    const std::array<OutputBlock, 2> silence{{
        OutputBlock{TrackKind::Programme, asSpan(silentA)},
        OutputBlock{TrackKind::Host, asSpan(silentB)}}};
    const OwnerResult silent = owner.submit(ticket, domain, silence, 2 * kFrames, kFrames);
    check(silent.ok && silent.committed && owner.expectedFirstFrame() == 3 * kFrames &&
              writer.pumpOnce().ok && programme->appends.size() == 3 &&
              host->appends.size() == 3 &&
              programme->appends[2].bytes == std::vector<std::uint8_t>(silentA.begin(), silentA.end()) &&
              host->appends[2].bytes == std::vector<std::uint8_t>(silentB.begin(), silentB.end()),
          "structural: independent equal silent buffers are accepted bit-exactly");

    check(owner.stop().ok && writer.drainAndFinish().ok &&
              writer.phase() == WriterPhase::finished &&
              take->status().phase == CoordinatorPhase::complete &&
              take->status().committedFrames == 3 * kFrames &&
              programme->seals.size() == 1 && programme->seals[0] == 3 * kFrames &&
              host->seals.size() == 1 && host->seals[0] == 3 * kFrames,
          "structural: only the three accepted coherent blocks complete and seal once");
}


// Synthetic valid fwck WAV artifact bytes in memory for the readback
// classification only. No file, path or real recording is created.
std::vector<std::uint8_t> syntheticWav(std::uint32_t frames, std::uint32_t origin) {
    constexpr std::uint32_t kChannels = 2;
    constexpr std::uint32_t kBytesPerFrame = kChannels * 4;
    constexpr std::uint32_t kRate = 48000;
    const std::size_t dataBytes = static_cast<std::size_t>(frames) * kBytesPerFrame;
    std::vector<std::uint8_t> out(44 + dataBytes + 24, 0);
    auto put16 = [&](std::size_t off, std::uint16_t v) {
        out[off] = static_cast<std::uint8_t>(v & 0xFF);
        out[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
    };
    auto put32 = [&](std::size_t off, std::uint32_t v) {
        for (int b = 0; b < 4; ++b)
            out[off + static_cast<std::size_t>(b)] = static_cast<std::uint8_t>((v >> (8 * b)) & 0xFF);
    };
    auto tag = [&](std::size_t off, const char* t) {
        for (int i = 0; i < 4; ++i) out[off + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(t[i]);
    };
    tag(0, "RIFF");
    put32(4, static_cast<std::uint32_t>(36 + dataBytes + 24));
    tag(8, "WAVE");
    tag(12, "fmt ");
    put32(16, 16);
    put16(20, 3); // IEEE float
    put16(22, kChannels);
    put32(24, kRate);
    put32(28, kRate * kBytesPerFrame);
    put16(32, kBytesPerFrame);
    put16(34, 32);
    tag(36, "data");
    put32(40, static_cast<std::uint32_t>(dataBytes));
    const std::size_t fwck = 44 + dataBytes;
    tag(fwck, "fwck");
    put32(fwck + 4, 16);
    put32(fwck + 8, origin);
    put32(fwck + 12, kRate);
    put32(fwck + 16, kBytesPerFrame);
    put32(fwck + 20, frames);
    return out;
}

fw::test::TakeReadbackResult readbackFor(const CoordinatorStatus& status,
                                         const std::vector<std::uint8_t>& pFile,
                                         const std::vector<std::uint8_t>& hFile,
                                         std::uint64_t tokenBase) {
    const std::array<TrackKind, 2> roster{TrackKind::Programme, TrackKind::Host};
    const std::array<fw::test::WavDeliveryArtifact, 2> artifacts{{
        fw::test::WavDeliveryArtifact{TrackKind::Programme,
                                      fw::test::WavArtifactIdentity{tokenBase},
                                      std::span<const std::uint8_t>(pFile)},
        fw::test::WavDeliveryArtifact{TrackKind::Host,
                                      fw::test::WavArtifactIdentity{tokenBase + 1},
                                      std::span<const std::uint8_t>(hFile)}}};
    return fw::test::validateTakeReadback(status, roster, artifacts);
}

struct OwnerFixture {
    std::unique_ptr<MemorySink> programme;
    std::unique_ptr<MemorySink> host;
    std::unique_ptr<MultiTrackTakeCoordinator> take;
    std::unique_ptr<MultiTrackStaging> staging;
    std::unique_ptr<SameClockStemAssembler> assembler;
    std::unique_ptr<SameClockBlockOwner> owner;
    std::unique_ptr<StagingWriterAdapter> writer;
    TakeTicket ticket{};
    ClockDomain domain{71, true};
    static constexpr std::uint32_t kFrames = 4;
    static constexpr std::uint32_t kBytesPerFrame = 8;

    explicit OwnerFixture(std::size_t capacityBlocks, const char* destination) {
        programme = std::make_unique<MemorySink>();
        host = std::make_unique<MemorySink>();
        take = std::make_unique<MultiTrackTakeCoordinator>(kBytesPerFrame);
        staging = std::make_unique<MultiTrackStaging>(capacityBlocks, 2, kBytesPerFrame, kFrames);
        const auto roster = programmeHost();
        check(take->arm(ArmRequest{TakeSource::LocalForeground, true, roster, destination, 1}).ok,
              "state-map: arm reviewed take");
        const std::array<SinkBinding, 2> bindings{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        check(take->bindSinks(bindings, destination, 1).ok, "state-map: bind sinks");
        const auto [beginResult, ticketOpt] = take->begin(1);
        check(beginResult.ok && ticketOpt.has_value(), "state-map: begin issues ticket");
        ticket = *ticketOpt;
        check(staging->start(1, ticket), "state-map: staging starts");
        assembler = std::make_unique<SameClockStemAssembler>(*staging, *take, kBytesPerFrame, kFrames);
        owner = std::make_unique<SameClockBlockOwner>(*assembler);
        writer = std::make_unique<StagingWriterAdapter>(*staging, *take);
        check(owner->bind(1, ticket, domain, roster), "state-map: owner binds");
        check(writer->bind(ticket), "state-map: writer binds");
    }
};

void ownerStopAbortFullAndReadbackStateMapping() {
    const auto makeBytes = [](std::uint8_t seed) {
        std::array<std::uint8_t, 4 * 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i * 7));
        return bytes;
    };
    const auto asSpan = [](const auto& bytes) {
        return std::span<const std::uint8_t>(bytes.data(), bytes.size());
    };
    const auto p0 = makeBytes(0x21), h0 = makeBytes(0x67);
    const auto p1 = makeBytes(0x42), h1 = makeBytes(0x9B);
    const auto p2 = makeBytes(0x63), h2 = makeBytes(0xAD);
    const std::array<OutputBlock, 2> b0{{
        OutputBlock{TrackKind::Programme, asSpan(p0)},
        OutputBlock{TrackKind::Host, asSpan(h0)}}};
    const std::array<OutputBlock, 2> b1{{
        OutputBlock{TrackKind::Programme, asSpan(p1)},
        OutputBlock{TrackKind::Host, asSpan(h1)}}};
    const std::array<OutputBlock, 2> b2{{
        OutputBlock{TrackKind::Programme, asSpan(p2)},
        OutputBlock{TrackKind::Host, asSpan(h2)}}};

    // Normal stop/drain: two complete blocks commit, stop gives the real
    // producer ack, writer drains and finishes, readback is complete.
    {
        OwnerFixture f(4, "owner-state-normal");
        check(f.owner->submit(f.ticket, f.domain, b0, 0, OwnerFixture::kFrames).committed &&
                  f.owner->submit(f.ticket, f.domain, b1, OwnerFixture::kFrames,
                                  OwnerFixture::kFrames).committed,
              "state-normal: two complete blocks commit");
        const AssemblerResult stopped = f.owner->stop();
        check(stopped.ok && f.owner->status().phase == OwnerPhase::stopped &&
                  f.staging->status().phase == StagingPhase::draining &&
                  f.staging->status().producerQuiesced,
              "state-normal: owner stop forwards the producer drain ack");
        check(f.writer->drainAndFinish().ok && f.writer->phase() == WriterPhase::finished &&
                  f.take->status().phase == CoordinatorPhase::complete &&
                  f.take->status().committedFrames == 2 * OwnerFixture::kFrames &&
                  f.programme->seals.size() == 1 && f.host->seals.size() == 1 &&
                  f.programme->seals[0] == 2 * OwnerFixture::kFrames &&
                  f.host->seals[0] == 2 * OwnerFixture::kFrames,
              "state-normal: writer drains and finishes with one seal per sink");
        const auto status = f.take->status();
        const auto pFile = syntheticWav(2 * OwnerFixture::kFrames, 0);
        const auto hFile = syntheticWav(2 * OwnerFixture::kFrames, 0);
        const auto readback = readbackFor(status, pFile, hFile, 901);
        check(readback.outcome == fw::test::TakeReadbackOutcome::complete &&
                  readback.complete && !readback.recoveredPrefix &&
                  readback.artifactsValid && readback.recovered &&
                  readback.error == fw::test::TakeReadbackError::none,
              "state-normal: complete status maps to complete readback");
    }

    // Full ring: a complete block rejected as full fails the owner closed
    // without advancing the interval; the writer overflow abort seals the
    // delivered prefix, and readback classifies it as recovered prefix,
    // never complete even though the seal itself passed.
    {
        OwnerFixture f(1, "owner-state-full");
        check(f.owner->submit(f.ticket, f.domain, b0, 0, OwnerFixture::kFrames).committed &&
                  f.writer->pumpOnce().hadBlock,
              "state-full: block 0 is delivered and frees the ring");
        check(f.owner->submit(f.ticket, f.domain, b1, OwnerFixture::kFrames,
                              OwnerFixture::kFrames).committed,
              "state-full: block 1 fills the single ring slot");
        const OwnerResult full = f.owner->submit(f.ticket, f.domain, b2,
                                                 2 * OwnerFixture::kFrames,
                                                 OwnerFixture::kFrames);
        check(!full.ok && !full.committed && full.error == OwnerError::staging_full &&
                  f.owner->status().phase == OwnerPhase::failed &&
                  f.owner->status().expectedFirstFrame == 2 * OwnerFixture::kFrames &&
                  f.owner->status().lastError == OwnerError::staging_full &&
                  f.staging->status().overflowed && f.staging->status().producerQuiesced &&
                  f.staging->status().pending == 1 &&
                  f.programme->appends.size() == 1 && f.host->appends.size() == 1,
              "state-full: overflow fails closed, records quiesce and leaves prefix only");
        check(!f.owner->stop().ok && f.owner->status().phase == OwnerPhase::failed &&
                  f.owner->status().lastError == OwnerError::staging_full,
              "state-full: failed owner refuses revival through stop and keeps the failure");
        check(!f.owner->abort().ok &&
                  !f.owner->submit(f.ticket, f.domain, b2, 2 * OwnerFixture::kFrames,
                                   OwnerFixture::kFrames)
                       .ok &&
                  f.owner->status().phase == OwnerPhase::failed &&
                  f.owner->status().lastError == OwnerError::staging_full &&
                  f.staging->status().pending == 1 &&
                  f.staging->status().enqueued == 2,
              "state-full: later refusals preserve the frozen overflow error and prefix");
        check(f.writer->requestAbort(StagingAbortReason::overflow) &&
                  f.writer->completeAbort().ok &&
                  f.writer->phase() == WriterPhase::aborted &&
                  f.writer->error() == WriterError::overflow,
              "state-full: writer completes the overflow abort through the quiesce ack");
        const auto status = f.take->status();
        check(status.phase == CoordinatorPhase::failed &&
                  status.error == CoordinatorError::overflow &&
                  status.committedFrames == OwnerFixture::kFrames &&
                  status.multi.has_value() && status.multi->recovered &&
                  f.programme->seals.size() == 1 && f.host->seals.size() == 1 &&
                  f.programme->seals[0] == OwnerFixture::kFrames &&
                  f.host->seals[0] == OwnerFixture::kFrames,
              "state-full: delivered 1-block prefix sealed once, take failed not complete");
        const auto pFile = syntheticWav(OwnerFixture::kFrames, 0);
        const auto hFile = syntheticWav(OwnerFixture::kFrames, 0);
        const auto readback = readbackFor(status, pFile, hFile, 911);
        check(readback.outcome == fw::test::TakeReadbackOutcome::recovered_common_prefix &&
                  !readback.complete && readback.recoveredPrefix &&
                  readback.artifactsValid && readback.recovered &&
                  readback.error == fw::test::TakeReadbackError::none,
              "state-full: passed-seal failed take is recovered prefix, never complete");
    }

    // Producer abort quiesce only: abort() reports abort_pending; the
    // writer must still request and complete the abort, dropping the
    // undelivered block and sealing only the delivered prefix.
    {
        OwnerFixture f(4, "owner-state-abort");
        check(f.owner->submit(f.ticket, f.domain, b0, 0, OwnerFixture::kFrames).committed &&
                  f.writer->pumpOnce().hadBlock &&
                  f.owner->submit(f.ticket, f.domain, b1, OwnerFixture::kFrames,
                                  OwnerFixture::kFrames).committed,
              "state-abort: block 0 delivered, block 1 staged");
        const AssemblerResult aborted = f.owner->abort();
        check(!aborted.ok && aborted.error == AssemblerError::abort_pending &&
                  !aborted.committed && f.owner->status().phase == OwnerPhase::aborted &&
                  f.owner->status().lastError == OwnerError::abort_pending &&
                  f.staging->status().phase == StagingPhase::open &&
                  f.staging->status().producerQuiesced &&
                  f.staging->status().pending == 1 &&
                  f.take->status().phase == CoordinatorPhase::running &&
                  f.programme->seals.empty() && f.host->seals.empty(),
              "state-abort: abort quiesces producer only and never fakes writer seal");
        check(!f.owner->submit(f.ticket, f.domain, b2, 2 * OwnerFixture::kFrames,
                               OwnerFixture::kFrames).ok &&
                  !f.owner->stop().ok && !f.owner->abort().ok &&
                  f.owner->status().phase == OwnerPhase::aborted &&
                  f.owner->status().lastError == OwnerError::abort_pending &&
                  f.staging->status().pending == 1 &&
                  f.take->status().phase == CoordinatorPhase::running,
              "state-abort: aborted owner accepts no further block and freezes abort_pending");
        check(f.writer->requestAbort(StagingAbortReason::interrupted) &&
                  f.writer->completeAbort().ok &&
                  f.writer->phase() == WriterPhase::aborted &&
                  f.writer->error() == WriterError::interrupted &&
                  f.staging->status().phase == StagingPhase::aborted &&
                  f.staging->status().dropped == 1,
              "state-abort: writer completes abort and drops the staged block only");
        const auto status = f.take->status();
        check(status.phase == CoordinatorPhase::failed &&
                  status.error == CoordinatorError::interrupted &&
                  status.committedFrames == OwnerFixture::kFrames &&
                  status.multi.has_value() && status.multi->recovered &&
                  f.programme->appends.size() == 1 && f.host->appends.size() == 1 &&
                  f.programme->seals.size() == 1 && f.programme->seals[0] == OwnerFixture::kFrames &&
                  f.host->seals.size() == 1 && f.host->seals[0] == OwnerFixture::kFrames,
              "state-abort: only delivered block reaches sinks and seals once");
        const auto pFile = syntheticWav(OwnerFixture::kFrames, 0);
        const auto hFile = syntheticWav(OwnerFixture::kFrames, 0);
        const auto readback = readbackFor(status, pFile, hFile, 921);
        check(readback.outcome == fw::test::TakeReadbackOutcome::recovered_common_prefix &&
                  !readback.complete && readback.recoveredPrefix &&
                  readback.error == fw::test::TakeReadbackError::none,
              "state-abort: structurally valid aborted artifacts stay recovered prefix");
    }

    // Old retained owner/token cannot push, stop or quiesce a newer take.
    {
        OwnerFixture f(4, "owner-state-old-token");
        check(f.owner->submit(f.ticket, f.domain, b0, 0, OwnerFixture::kFrames).committed &&
                  f.writer->pumpOnce().hadBlock,
              "state-old: generation 1 commits and delivers block 0");
        const TakeTicket ticket1 = f.ticket;
        // Finish generation 1 without telling the retained old owner.
        check(f.staging->stopDrain() && f.writer->drainAndFinish().ok &&
                  f.take->status().phase == CoordinatorPhase::complete &&
                  f.take->stop().ok && f.take->phase() == CoordinatorPhase::idle,
              "state-old: generation 1 finishes and resets");
        auto p2 = std::make_unique<MemorySink>();
        auto h2 = std::make_unique<MemorySink>();
        const auto roster = programmeHost();
        check(f.take->arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                                     "owner-state-new-take", 2})
                  .ok,
              "state-old: generation 2 arms");
        const std::array<SinkBinding, 2> bindings2{{
            SinkBinding{TrackKind::Programme, p2.get()},
            SinkBinding{TrackKind::Host, h2.get()}}};
        check(f.take->bindSinks(bindings2, "owner-state-new-take", 2).ok,
              "state-old: generation 2 sinks bind");
        const auto [begin2, ticket2Opt] = f.take->begin(2);
        check(begin2.ok && ticket2Opt.has_value(), "state-old: generation 2 begins");
        const TakeTicket ticket2 = *ticket2Opt;
        check(f.staging->start(2, ticket2), "state-old: generation 2 staging starts");
        auto assembler2 = std::make_unique<SameClockStemAssembler>(*f.staging, *f.take, 8,
                                                                  OwnerFixture::kFrames);
        auto owner2 = std::make_unique<SameClockBlockOwner>(*assembler2);
        check(owner2->bind(2, ticket2, f.domain, roster),
              "state-old: generation 2 owner binds");
        StagingWriterAdapter writer2(*f.staging, *f.take);
        check(writer2.bind(ticket2), "state-old: generation 2 writer binds");
        check(f.owner->status().phase == OwnerPhase::open,
              "state-old: retained old owner still believes it is open");

        const OwnerResult stale =
            f.owner->submit(ticket1, f.domain, b0, OwnerFixture::kFrames,
                            OwnerFixture::kFrames);
        check(!stale.ok && stale.error == OwnerError::stale_ticket && !stale.committed &&
                  f.owner->status().phase == OwnerPhase::failed,
              "state-old: stale old owner submission is refused and fails closed");
        check(!f.owner->stop().ok && !f.owner->abort().ok &&
                  f.owner->status().phase == OwnerPhase::failed &&
                  f.owner->status().lastError == OwnerError::stale_ticket &&
                  f.staging->status().phase == StagingPhase::open &&
                  !f.staging->status().producerQuiesced &&
                  f.staging->status().pending == 0 && f.staging->status().enqueued == 0 &&
                  f.staging->status().nextFrame == 0 && p2->appends.empty() &&
                  h2->appends.empty() && p2->seals.empty() && h2->seals.empty(),
              "state-old: stale push/stop/abort never touches the new take");
        check(!owner2->submit(ticket1, f.domain, b0, 0, OwnerFixture::kFrames).ok &&
                  owner2->status().lastError == OwnerError::stale_ticket &&
                  owner2->status().phase == OwnerPhase::open,
              "state-old: new owner rejects the old ticket before mutation");
        const OwnerResult fresh =
            owner2->submit(ticket2, f.domain, b1, 0, OwnerFixture::kFrames);
        check(fresh.ok && fresh.committed && writer2.pumpOnce().ok && p2->appends.size() == 1 &&
                  h2->appends.size() == 1 && p2->appends[0].bytes ==
                      std::vector<std::uint8_t>(p1.begin(), p1.end()) &&
                  h2->appends[0].bytes == std::vector<std::uint8_t>(h1.begin(), h1.end()),
              "state-old: new owner still commits and delivers its own take");
        check(owner2->stop().ok && writer2.drainAndFinish().ok &&
                  f.take->status().phase == CoordinatorPhase::complete &&
                  f.take->status().committedFrames == OwnerFixture::kFrames &&
                  p2->seals.size() == 1 && h2->seals.size() == 1 &&
                  f.programme->appends.size() == 1,
              "state-old: new take completes and old take/sinks untouched");
    }
}


void oneSourceMultiTapRequiresExplicitBoundedCanonicalCopy() {
    OwnerFixture f(4, "owner-canonical-copy");
    std::array<std::uint8_t, 4 * 8> source{};
    for (std::size_t i = 0; i < source.size(); ++i)
        source[i] = static_cast<std::uint8_t>(0x39 ^ static_cast<std::uint8_t>(i * 17));
    const std::span<const std::uint8_t> sourceSpan(source.data(), source.size());
    const std::array<OutputBlock, 2> aliased{{
        OutputBlock{TrackKind::Programme, sourceSpan},
        OutputBlock{TrackKind::Host, sourceSpan}}};
    const OwnerResult rejected =
        f.owner->submit(f.ticket, f.domain, aliased, 0, OwnerFixture::kFrames);
    check(!rejected.ok && !rejected.committed && rejected.error == OwnerError::duplicate_view &&
              f.owner->status().phase == OwnerPhase::open &&
              f.owner->status().expectedFirstFrame == 0 &&
              f.staging->status().enqueued == 0 && f.programme->appends.empty() &&
              f.host->appends.empty(),
          "canonical-copy: aliased multi-tap view is refused without accepting a guess");

    // The same source can legitimately feed two planned tracks only when
    // the caller explicitly copies it into independent pre-allocated views.
    CanonicalBlockCopies copies(OwnerFixture::kFrames, OwnerFixture::kBytesPerFrame, 2);
    check(copies.framesPerBlock() == OwnerFixture::kFrames &&
              copies.bytesPerFrame() == OwnerFixture::kBytesPerFrame &&
              copies.maxTracks() == 2 && copies.blockBytes() == source.size(),
          "canonical-copy: bounded geometry is frozen at construction");
    std::array<OutputBlock, 2> prepared{};
    const std::span<const std::uint8_t> shortSource(source.data(), source.size() - 1);
    const std::array<OutputBlock, 2> badShape{{
        OutputBlock{TrackKind::Programme, sourceSpan},
        OutputBlock{TrackKind::Host, shortSource}}};
    check(!copies.prepare(badShape, OwnerFixture::kFrames, prepared) &&
              prepared[0].bytes.empty() && prepared[1].bytes.empty(),
          "canonical-copy: invalid shape is rejected before writing prepared views");
    check(!copies.prepare(aliased, OwnerFixture::kFrames - 1, prepared),
          "canonical-copy: wrong block count is rejected");
    check(copies.prepare(aliased, OwnerFixture::kFrames, prepared),
          "canonical-copy: one source is copied to two independent slots");
    check(prepared[0].kind == TrackKind::Programme && prepared[1].kind == TrackKind::Host &&
              prepared[0].bytes.data() != prepared[1].bytes.data() &&
              prepared[0].bytes.data() != source.data() &&
              prepared[1].bytes.data() != source.data() &&
              std::equal(prepared[0].bytes.begin(), prepared[0].bytes.end(), source.begin()) &&
              std::equal(prepared[1].bytes.begin(), prepared[1].bytes.end(), source.begin()),
          "canonical-copy: prepared views are distinct and bit-identical to the source");
    check(!copies.prepare(prepared, OwnerFixture::kFrames, prepared),
          "canonical-copy: feeding its own storage back is refused without aliasing copy");

    const OwnerResult committed =
        f.owner->submit(f.ticket, f.domain, prepared, 0, OwnerFixture::kFrames);
    check(committed.ok && committed.committed && f.owner->expectedFirstFrame() == 4 &&
              f.writer->pumpOnce().hadBlock && f.programme->appends.size() == 1 &&
              f.host->appends.size() == 1 &&
              f.programme->appends[0].bytes ==
                  std::vector<std::uint8_t>(source.begin(), source.end()) &&
              f.host->appends[0].bytes ==
                  std::vector<std::uint8_t>(source.begin(), source.end()),
          "canonical-copy: owner accepts the explicitly copied multi-tap block once");
    check(f.owner->stop().ok && f.writer->drainAndFinish().ok &&
              f.take->status().phase == CoordinatorPhase::complete &&
              f.take->status().committedFrames == OwnerFixture::kFrames &&
              f.programme->seals.size() == 1 && f.host->seals.size() == 1,
          "canonical-copy: copied block still seals exactly once per sink");
}

void lateGapAndMixedClockRejectedWithoutFabricatingFrames() {
    OwnerFixture f(4, "owner-state-late-gap-clock");
    const auto makeBytes = [](std::uint8_t seed) {
        std::array<std::uint8_t, 4 * 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i * 11));
        return bytes;
    };
    const auto asSpan = [](const auto& bytes) {
        return std::span<const std::uint8_t>(bytes.data(), bytes.size());
    };
    const auto p0 = makeBytes(0x15), h0 = makeBytes(0x6A);
    const auto p1 = makeBytes(0x2B), h1 = makeBytes(0x7C);
    const auto p2 = makeBytes(0x3D), h2 = makeBytes(0x8E);
    const auto blockOf = [&](const auto& p, const auto& h) {
        return std::array<OutputBlock, 2>{{
            OutputBlock{TrackKind::Programme, asSpan(p)},
            OutputBlock{TrackKind::Host, asSpan(h)}}};
    };
    const auto b0 = blockOf(p0, h0);
    const auto b1 = blockOf(p1, h1);
    const auto b2 = blockOf(p2, h2);
    const auto checkNoMutation = [&](const char* message) {
        const OwnerStatus status = f.owner->status();
        const StagingStatus staged = f.staging->status();
        check(status.phase == OwnerPhase::open && staged.phase == StagingPhase::open &&
                  staged.pending == 0 && staged.enqueued == status.expectedFirstFrame / 4 &&
                  staged.nextFrame == status.expectedFirstFrame && !staged.overflowed &&
                  f.assembler->status().presentTracks == 0 &&
                  f.programme->appends.size() == status.expectedFirstFrame / 4 &&
                  f.host->appends.size() == status.expectedFirstFrame / 4,
              message);
    };

    // Gap before the first block must not zero-fill the missing interval.
    const OwnerResult initialGap = f.owner->submit(f.ticket, f.domain, b0, 4, 4);
    check(!initialGap.ok && !initialGap.committed &&
              initialGap.error == OwnerError::frame_gap &&
              ownerErrorName(initialGap.error) == "frame_gap" &&
              f.owner->status().expectedFirstFrame == 0 &&
              f.owner->status().lastError == OwnerError::frame_gap,
          "late-gap: initial frame gap is reported explicitly");
    checkNoMutation("late-gap: initial gap fabricates no frame or state");

    // Mixed trusted clocks and untrusted domains are refused before any
    // partial track is stored; no async different-clock stitching.
    const OwnerResult mixed = f.owner->submit(f.ticket, ClockDomain{72, true}, b0, 0, 4);
    check(!mixed.ok && mixed.error == OwnerError::mixed_clock_domain &&
              ownerErrorName(mixed.error) == "mixed_clock_domain" &&
              f.owner->status().expectedFirstFrame == 0,
          "late-gap: a different trusted clock domain is rejected as mixed");
    const OwnerResult untrusted = f.owner->submit(f.ticket, ClockDomain{71, false}, b0, 0, 4);
    check(!untrusted.ok && untrusted.error == OwnerError::untrusted_clock_domain,
          "late-gap: an untrusted clock domain is rejected");
    checkNoMutation("late-gap: mixed/untrusted clock stores no partial track or frame");

    check(f.owner->submit(f.ticket, f.domain, b0, 0, 4).committed &&
              f.writer->pumpOnce().hadBlock &&
              f.programme->appends.size() == 1 && f.host->appends.size() == 1,
          "late-gap: valid block 0 commits and pumps");

    // A late callback for the already-consumed interval must not replay,
    // overwrite or advance; a gap ahead must not synthesize skipped frames.
    const OwnerResult late = f.owner->submit(f.ticket, f.domain, b0, 0, 4);
    check(!late.ok && !late.committed && late.error == OwnerError::late_block &&
              ownerErrorName(late.error) == "late_block" &&
              f.owner->status().expectedFirstFrame == 4 &&
              f.owner->status().lastError == OwnerError::late_block,
          "late-gap: late block is reported explicitly");
    checkNoMutation("late-gap: late block leaves the committed prefix unchanged");
    const OwnerResult gap = f.owner->submit(f.ticket, f.domain, b2, 8, 4);
    check(!gap.ok && !gap.committed && gap.error == OwnerError::frame_gap &&
              f.owner->status().expectedFirstFrame == 4 &&
              f.owner->status().lastError == OwnerError::frame_gap,
          "late-gap: frame gap is reported explicitly");
    checkNoMutation("late-gap: gap invents neither skipped block nor zero frames");

    // Clock drift at the next interval: a different trusted domain id
    // cannot be stitched into the bound take; same-frame retry under the
    // bound domain still commits exactly the complete block.
    const OwnerResult drifted = f.owner->submit(f.ticket, ClockDomain{72, true}, b1, 4, 4);
    check(!drifted.ok && drifted.error == OwnerError::mixed_clock_domain &&
              f.owner->status().expectedFirstFrame == 4 &&
              f.assembler->status().presentTracks == 0,
          "late-gap: drifted clock at the next interval is rejected");
    checkNoMutation("late-gap: drifted clock leaves no pending chunk");
    // Wrong block length is rejected, never padded or truncated.
    const std::array<OutputBlock, 2> shortBlock{{
        OutputBlock{TrackKind::Programme, std::span<const std::uint8_t>(p1.data(), p1.size() - 8)},
        OutputBlock{TrackKind::Host, std::span<const std::uint8_t>(h1.data(), h1.size() - 8)}}};
    const OwnerResult driftLength = f.owner->submit(f.ticket, f.domain, shortBlock, 4, 3);
    check(!driftLength.ok && driftLength.error == OwnerError::bad_shape &&
              f.owner->status().expectedFirstFrame == 4 &&
              f.owner->status().phase == OwnerPhase::open,
          "late-gap: drifted block length is rejected as bad_shape, not padded");
    const OwnerResult retry = f.owner->submit(f.ticket, f.domain, b1, 4, 4);
    check(retry.ok && retry.committed && f.owner->status().expectedFirstFrame == 8 &&
              f.writer->pumpOnce().hadBlock &&
              f.programme->appends.size() == 2 && f.host->appends.size() == 2 &&
              f.programme->appends[1].bytes ==
                  std::vector<std::uint8_t>(p1.begin(), p1.end()) &&
              f.host->appends[1].bytes == std::vector<std::uint8_t>(h1.begin(), h1.end()),
          "late-gap: same-frame retry under the bound domain commits the intended block");

    check(f.owner->stop().ok && f.writer->drainAndFinish().ok &&
              f.writer->phase() == WriterPhase::finished &&
              f.take->status().phase == CoordinatorPhase::complete &&
              f.take->status().committedFrames == 8 &&
              f.programme->appends.size() == 2 && f.host->appends.size() == 2 &&
              f.programme->seals.size() == 1 && f.programme->seals[0] == 8 &&
              f.host->seals.size() == 1 && f.host->seals[0] == 8,
          "late-gap: only the two real 4-frame blocks are sealed; no fabricated metadata");
}


// One-shot allocation failure during owner/producer preparation must
// fail closed without touching the old take and must not let any probe
// produce into a newer take before that take issues its own token.
void preparationAllocationFailurePreservesOldTakeAndNeedsNewToken() {
    OwnerFixture f(4, "owner-alloc-failure-preserve-take-state");
    const auto roster = programmeHost();
    auto probeAssembler = std::make_unique<SameClockStemAssembler>(
        *f.staging, *f.take, OwnerFixture::kBytesPerFrame, OwnerFixture::kFrames);
    auto ownerProbe = std::make_unique<SameClockBlockOwner>(*probeAssembler);
    fw::test::SameClockSyntheticBlockProducer producerProbe(*probeAssembler);
    std::array<Frame, OwnerFixture::kFrames> pFrames{};
    std::array<Frame, OwnerFixture::kFrames> hFrames{};
    for (std::size_t i = 0; i < OwnerFixture::kFrames; ++i) {
        pFrames[i] = {0.11f + 0.01f * static_cast<float>(i),
                      -0.07f - 0.01f * static_cast<float>(i)};
        hFrames[i] = {-0.23f - 0.01f * static_cast<float>(i),
                      0.19f + 0.01f * static_cast<float>(i)};
    }
    const std::array<fw::test::CaptureTrackBlock, 2> batch{{
        {TrackKind::Programme, std::span<const Frame>(pFrames)},
        {TrackKind::Host, std::span<const Frame>(hFrames)}}};

    // The long destination forces coordinator.status() to allocate
    // while copying the plan. Both owner and producer bind() must fail
    // closed without publishing a half-bound object.
    g_failNextAllocation = true;
    const bool ownerBound = ownerProbe->bind(1, f.ticket, f.domain, roster);
    check(!ownerBound && !g_failNextAllocation,
          "alloc-prep: owner bind fails on the injected allocation");
    check(ownerProbe->status().phase == OwnerPhase::idle &&
              ownerProbe->status().generation == 0 &&
              ownerProbe->status().expectedFirstFrame == 0 &&
              ownerProbe->status().lastError == OwnerError::none &&
              probeAssembler->status().phase == AssemblerPhase::idle,
          "alloc-prep: failed owner bind publishes no partial owner or assembler state");
    g_failNextAllocation = true;
    const bool producerBound = producerProbe.bind(1, f.ticket, f.domain, roster);
    check(!producerBound && !g_failNextAllocation &&
              producerProbe.phase() == fw::test::CaptureProducerPhase::idle &&
              producerProbe.roster().empty() &&
              producerProbe.expectedFirstFrame() == 0,
          "alloc-prep: producer bind fails on the injected allocation");
    const auto early = producerProbe.pushBlock(f.ticket, f.domain, batch, 0,
                                               OwnerFixture::kFrames);
    check(!early.ok && !early.committed &&
              early.error == fw::test::CaptureBlockError::wrong_state &&
              f.take->status().phase == CoordinatorPhase::running &&
              f.take->status().generation == 1 &&
              f.owner->status().phase == OwnerPhase::open &&
              f.staging->status().phase == StagingPhase::open &&
              f.staging->status().nextFrame == 0 &&
              f.programme->appends.empty() && f.host->appends.empty() &&
              f.programme->seals.empty() && f.host->seals.empty(),
          "alloc-prep: old take state is preserved and no probe can produce while idle");

    const auto makeBytes = [](std::uint8_t seed) {
        std::array<std::uint8_t, 4 * 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i * 9));
        return bytes;
    };
    const auto asSpan = [](const auto& bytes) {
        return std::span<const std::uint8_t>(bytes.data(), bytes.size());
    };
    const auto p0 = makeBytes(0x19), h0 = makeBytes(0x73);
    const std::array<OutputBlock, 2> block0{{
        OutputBlock{TrackKind::Programme, asSpan(p0)},
        OutputBlock{TrackKind::Host, asSpan(h0)}}};
    check(f.owner->submit(f.ticket, f.domain, block0, 0, OwnerFixture::kFrames).committed &&
              f.writer->pumpOnce().hadBlock &&
              f.owner->stop().ok && f.writer->drainAndFinish().ok &&
              f.take->status().phase == CoordinatorPhase::complete &&
              f.take->stop().ok && f.take->phase() == CoordinatorPhase::idle,
          "alloc-prep: old take keeps producing and completes after failed preparation");

    auto p2 = std::make_unique<MemorySink>();
    auto h2 = std::make_unique<MemorySink>();
    check(f.take->arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                                 "owner-alloc-new-take", 2})
              .ok,
          "alloc-prep: generation 2 arms");
    const std::array<SinkBinding, 2> bindings2{{
        SinkBinding{TrackKind::Programme, p2.get()},
        SinkBinding{TrackKind::Host, h2.get()}}};
    check(f.take->bindSinks(bindings2, "owner-alloc-new-take", 2).ok,
          "alloc-prep: generation 2 sinks bind");
    check(!producerProbe.bind(2, f.ticket, f.domain, roster) &&
              producerProbe.phase() == fw::test::CaptureProducerPhase::idle &&
              f.staging->status().phase == StagingPhase::closed &&
              f.staging->status().nextFrame == OwnerFixture::kFrames &&
              p2->appends.empty() && h2->appends.empty(),
          "alloc-prep: no new-take production before a fresh token is issued");
    const auto [begin2, ticket2Opt] = f.take->begin(2);
    check(begin2.ok && ticket2Opt.has_value(), "alloc-prep: generation 2 begins");
    const TakeTicket ticket2 = *ticket2Opt;
    check(f.staging->start(2, ticket2), "alloc-prep: generation 2 staging starts");
    check(!producerProbe.bind(2, f.ticket, f.domain, roster) &&
              producerProbe.phase() == fw::test::CaptureProducerPhase::idle &&
              f.take->status().generation == 2 &&
              f.take->status().phase == CoordinatorPhase::running &&
              f.staging->status().generation == 2 &&
              f.staging->status().nextFrame == 0,
          "alloc-prep: old token cannot bind or produce into the new take");
    check(producerProbe.bind(2, ticket2, f.domain, roster),
          "alloc-prep: explicit new token allows producer bind");
    const auto fresh = producerProbe.pushBlock(ticket2, f.domain, batch, 0,
                                               OwnerFixture::kFrames);
    check(fresh.ok && fresh.committed, "alloc-prep: new take commits with its own token");
    StagingWriterAdapter writer2(*f.staging, *f.take);
    check(writer2.bind(ticket2) && writer2.pumpOnce().hadBlock &&
              producerProbe.stop().ok && writer2.drainAndFinish().ok &&
              writer2.phase() == WriterPhase::finished &&
              f.take->status().phase == CoordinatorPhase::complete &&
              f.take->status().generation == 2 &&
              f.take->status().committedFrames == OwnerFixture::kFrames &&
              p2->appends.size() == 1 && h2->appends.size() == 1 &&
              p2->seals.size() == 1 && h2->seals.size() == 1 &&
              f.programme->appends.size() == 1 && f.host->appends.size() == 1 &&
              f.programme->seals.size() == 1 && f.host->seals.size() == 1,
          "alloc-prep: new take artifacts stay separate from the preserved old take");
}

void stalledWriterKeepsOwnerSubmitAllocationFreeAndExplicitlyFull() {
    auto programme = std::make_unique<StallingMemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(1, 2, 8, 4);
    const auto roster = programmeHost();
    check(take->arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                               "owner-stalled-writer", 1})
              .ok,
          "stalled: reviewed two-track take arms");
    const std::array<SinkBinding, 2> bindings{{
        SinkBinding{TrackKind::Programme, programme.get()},
        SinkBinding{TrackKind::Host, host.get()}}};
    check(take->bindSinks(bindings, "owner-stalled-writer", 1).ok,
          "stalled: mock sinks bind in plan order");
    const auto [beginResult, ticketOpt] = take->begin(1);
    check(beginResult.ok && ticketOpt.has_value(), "stalled: begin issues ticket");
    const TakeTicket ticket = *ticketOpt;
    check(staging->start(1, ticket), "stalled: staging starts");
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take, 8, 4);
    auto owner = std::make_unique<SameClockBlockOwner>(*assembler);
    StagingWriterAdapter writer(*staging, *take);
    check(writer.bind(ticket), "stalled: writer binds");
    const ClockDomain domain{91, true};
    check(owner->bind(1, ticket, domain, roster), "stalled: owner binds");

    const auto makeBytes = [](std::uint8_t seed) {
        std::array<std::uint8_t, 4 * 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(i * 5));
        return bytes;
    };
    const auto p0 = makeBytes(0x13), h0 = makeBytes(0x71);
    const auto p1 = makeBytes(0x35), h1 = makeBytes(0x93);
    const auto p2 = makeBytes(0x57), h2 = makeBytes(0xB5);
    const auto spanOf = [](const auto& bytes) {
        return std::span<const std::uint8_t>(bytes.data(), bytes.size());
    };
    const auto block = [&](const auto& p, const auto& h) {
        return std::array<OutputBlock, 2>{{
            OutputBlock{TrackKind::Programme, spanOf(p)},
            OutputBlock{TrackKind::Host, spanOf(h)}}};
    };
    const auto b0 = block(p0, h0);
    const auto b1 = block(p1, h1);
    const auto b2 = block(p2, h2);
    check(owner->submit(ticket, domain, b0, 0, 4).committed,
          "stalled: block 0 commits before the writer stalls");

    ShortBarrier sinkEntered(2), sinkRelease(2);
    programme->stallEntered = &sinkEntered;
    programme->stallRelease = &sinkRelease;
    WriterResult pumped{};
    std::thread writerThread([&] { pumped = writer.pumpOnce(); });
    const bool entered = sinkEntered.arriveAndWait();
    check(entered && !sinkEntered.timedOut(),
          "stalled: writer reached the deterministic sink barrier");
    check(programme->appends.empty() && host->appends.empty(),
          "stalled: no sink write is visible while the writer is held");

    g_allocationCount = 0;
    g_countAllocations = true;
    const OwnerResult second = owner->submit(ticket, domain, b1, 4, 4);
    const OwnerResult full = owner->submit(ticket, domain, b2, 8, 4);
    const OwnerResult refusedAgain = owner->submit(ticket, domain, b2, 8, 4);
    g_countAllocations = false;
    const std::size_t allocationsDuringSubmit = g_allocationCount;
    const StagingStatus duringFull = staging->status();
    check(second.ok && second.committed && owner->expectedFirstFrame() == 8,
          "stalled: block 1 fills the freed single ring slot while the writer is held");
    check(!full.ok && !full.committed && full.error == OwnerError::staging_full &&
              !refusedAgain.ok && refusedAgain.error == OwnerError::wrong_state &&
              owner->status().phase == OwnerPhase::failed &&
              owner->status().lastError == OwnerError::staging_full &&
              owner->status().expectedFirstFrame == 8 &&
              duringFull.phase == StagingPhase::open && duringFull.overflowed &&
              duringFull.overflowCount == 1 && duringFull.pending == 1 &&
              duringFull.enqueued == 2 && duringFull.nextFrame == 8 &&
              duringFull.producerQuiesced,
          "stalled: full is an explicit bounded rejection with stable failed state");
    check(allocationsDuringSubmit == 0,
          "stalled: submit and its explicit full rejection perform no heap allocation");
    check(programme->appends.empty() && host->appends.empty(),
          "stalled: held writer still has no sink write after the full rejection");

    const bool released = sinkRelease.arriveAndWait();
    writerThread.join();
    check(released && !sinkRelease.timedOut(), "stalled: sink barrier released without timeout");
    check(pumped.ok && pumped.hadBlock && programme->appends.size() == 1 &&
              host->appends.size() == 1 &&
              programme->appends[0].bytes == std::vector<std::uint8_t>(p0.begin(), p0.end()) &&
              host->appends[0].bytes == std::vector<std::uint8_t>(h0.begin(), h0.end()) &&
              programme->appends[0].firstFrame == 0,
          "stalled: releasing the writer delivers only the committed block 0");
    check(writer.requestAbort(StagingAbortReason::overflow) &&
              writer.completeAbort().ok && writer.phase() == WriterPhase::aborted &&
              writer.error() == WriterError::overflow &&
              staging->status().phase == StagingPhase::aborted &&
              staging->status().dropped == 1 &&
              take->status().phase == CoordinatorPhase::failed &&
              take->status().error == CoordinatorError::overflow &&
              take->status().committedFrames == 4 &&
              programme->seals.size() == 1 && programme->seals[0] == 4 &&
              host->seals.size() == 1 && host->seals[0] == 4 &&
              programme->appends.size() == 1 && host->appends.size() == 1,
          "stalled: overflow abort drops only staged block 1 and seals the delivered 4-frame prefix");
}

// Minimal, deterministic copy-byte count for the existing owner ->
// assembler -> staging -> writer -> coordinator path at 1, 2 and 3
// tracks. This is a bounded synthetic byte-count check only: it uses no
// timers, makes no scheduling or hard-realtime claim and opens no
// device or file.
void boundedSyntheticCopyByteCountForOneTwoThreeTracks() {
    struct CountingSink final : MultiTrackSink {
        std::uint64_t bytes = 0;
        std::uint64_t calls = 0;
        std::uint64_t sealed = 0;
        std::uint64_t sealCalls = 0;
        bool append(std::span<const std::uint8_t> payload, std::uint32_t) noexcept override {
            bytes += payload.size();
            ++calls;
            return true;
        }
        bool seal(std::uint32_t committed) noexcept override {
            sealed = committed;
            ++sealCalls;
            return true;
        }
    };
    constexpr std::uint32_t kFrames = 4;
    constexpr std::uint32_t kBytesPerFrame = 8;
    constexpr std::uint32_t kBlocks = 16;
    const std::array<TrackKind, 3> kinds{TrackKind::Programme, TrackKind::Host,
                                         TrackKind::Guest};
    for (std::size_t tracks = 1; tracks <= 3; ++tracks) {
        std::array<TakeTrack, 3> roster{};
        std::array<std::unique_ptr<CountingSink>, 3> sinks{};
        std::array<SinkBinding, 3> bindings{};
        for (std::size_t t = 0; t < tracks; ++t) {
            roster[t] = TakeTrack::reviewedTrack(kinds[t]);
            sinks[t] = std::make_unique<CountingSink>();
            bindings[t] = SinkBinding{kinds[t], sinks[t].get()};
        }
        const std::string destination = "owner-byte-count-" + std::to_string(tracks);
        MultiTrackTakeCoordinator take(kBytesPerFrame);
        MultiTrackStaging staging(4, tracks, kBytesPerFrame, kFrames);
        const auto rosterSpan = std::span<const TakeTrack>(roster.data(), tracks);
        check(take.arm(ArmRequest{TakeSource::LocalForeground, true, rosterSpan,
                                  destination, 1})
                  .ok,
              "byte-count: reviewed take arms");
        check(take.bindSinks(std::span<const SinkBinding>(bindings.data(), tracks),
                             destination, 1)
                  .ok,
              "byte-count: sinks bind in plan order");
        const auto [beginResult, ticketOpt] = take.begin(1);
        check(beginResult.ok && ticketOpt.has_value(), "byte-count: begin issues ticket");
        const TakeTicket ticket = *ticketOpt;
        check(staging.start(1, ticket), "byte-count: staging starts");
        SameClockStemAssembler assembler(staging, take, kBytesPerFrame, kFrames);
        SameClockBlockOwner owner(assembler);
        const ClockDomain domain{81, true};
        check(owner.bind(1, ticket, domain, rosterSpan), "byte-count: owner binds");
        StagingWriterAdapter writer(staging, take);
        check(writer.bind(ticket), "byte-count: writer binds");

        std::array<std::array<std::uint8_t, kFrames * kBytesPerFrame>, 3> source{};
        for (std::uint32_t block = 0; block < kBlocks; ++block) {
            std::array<OutputBlock, 3> outputs{};
            for (std::size_t t = 0; t < tracks; ++t) {
                for (std::size_t i = 0; i < source[t].size(); ++i)
                    source[t][i] = static_cast<std::uint8_t>((block * 17 + t * 31 + i) & 0xFF);
                outputs[t] = OutputBlock{
                    kinds[t], std::span<const std::uint8_t>(source[t].data(), source[t].size())};
            }
            const OwnerResult pushed =
                owner.submit(ticket, domain, std::span<const OutputBlock>(outputs.data(), tracks),
                             block * kFrames, kFrames);
            check(pushed.ok && pushed.committed, "byte-count: complete block commits");
            check(writer.pumpOnce().ok, "byte-count: committed block pumps");
        }
        check(owner.stop().ok && writer.drainAndFinish().ok &&
                  writer.phase() == WriterPhase::finished &&
                  take.status().phase == CoordinatorPhase::complete,
              "byte-count: bounded take finishes cleanly");
        const std::uint64_t perTrackBytes =
            static_cast<std::uint64_t>(kBlocks) * kFrames * kBytesPerFrame;
        for (std::size_t t = 0; t < tracks; ++t) {
            check(sinks[t]->bytes == perTrackBytes && sinks[t]->calls == kBlocks &&
                      sinks[t]->sealCalls == 1 && sinks[t]->sealed == kBlocks * kFrames,
                  "byte-count: each track sees exactly its bounded payload bytes once");
        }
        check(static_cast<std::uint64_t>(take.status().committedFrames) == kBlocks * kFrames &&
                  take.status().acceptedFrames == perTrackBytes / kBytesPerFrame &&
                  owner.status().expectedFirstFrame == kBlocks * kFrames,
              "byte-count: frame and byte accounting stay linear and bounded");
    }
}

void preparedHandoffGateRollbackAndProducerWriterRetry() {
    // Allocation-free control handoff gate: all objects must be already
    // prepared for the same generation, ticket and trusted domain.
    {
        OwnerFixture f(4, "owner-handoff-gate");
        check(fw::multitrack_control::callbackHandoffReady(
                  *f.take, *f.staging, *f.owner, *f.writer, 1, f.ticket, f.domain),
              "handoff: fully prepared take is ready for callback handoff");
        check(!fw::multitrack_control::callbackHandoffReady(
                  *f.take, *f.staging, *f.owner, *f.writer, 2, f.ticket, f.domain),
              "handoff: wrong generation is refused");
        TakeTicket wrongTicket = f.ticket;
        ++wrongTicket.serial;
        check(!fw::multitrack_control::callbackHandoffReady(
                  *f.take, *f.staging, *f.owner, *f.writer, 1, wrongTicket, f.domain),
              "handoff: wrong ticket is refused");
        ClockDomain untrusted{71, false};
        check(!fw::multitrack_control::callbackHandoffReady(
                  *f.take, *f.staging, *f.owner, *f.writer, 1, f.ticket, untrusted),
              "handoff: untrusted clock domain is refused");
        check(f.owner->stop().ok &&
                  !fw::multitrack_control::callbackHandoffReady(
                      *f.take, *f.staging, *f.owner, *f.writer, 1, f.ticket, f.domain) &&
                  f.writer->drainAndFinish().ok &&
                  f.take->status().phase == CoordinatorPhase::complete,
              "handoff: a stopped producer is no longer handoff-ready");
    }

    // Failed activation rolls the staged control objects back instead of
    // leaving a running coordinator or an open staging ring.
    {
        auto programme = std::make_unique<MemorySink>();
        auto host = std::make_unique<MemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        SameClockStemAssembler assembler(staging, take, 8, 4);
        SameClockBlockOwner owner(assembler);
        StagingWriterAdapter writer(staging, take);
        const auto roster = programmeHost();
        const auto validated = fw::multitrack_control::validatePreparedControl(
            8, 4, 4, roster);
        check(validated.ok, "prepared-control: valid geometry/roster accepted");
        check(fw::multitrack_control::armPreparedTake(
                  take, roster, "prepared-control-rollback", 1)
                  .ok,
              "prepared-control: reviewed take arms");
        const std::array<SinkBinding, 2> bindings{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        const fw::multitrack_control::PreparedActivation activation{
            roster, bindings, "prepared-control-rollback", 1,
            ClockDomain{72, false}};
        const auto failed = fw::multitrack_control::activatePreparedTake(
            take, staging, owner, writer, activation);
        check(!failed.ok &&
                  failed.error == fw::multitrack_control::PreparedTakeError::owner_bind_failed &&
                  failed.rolledBack &&
                  take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::aborted &&
                  owner.status().phase == OwnerPhase::idle &&
                  writer.phase() == WriterPhase::idle &&
                  programme->appends.empty() && host->appends.empty(),
              "prepared-control: failed activation rolls back coordinator and staging");
    }

    // Real producer + writer failure cleanup, coordinator/staging recycle
    // and fresh generation retry without touching the failed take's
    // retained artifacts. Deterministic and synchronous; no real clock,
    // hard-realtime or thread interleaving claim.
    {
        struct FailingMemorySink final : MemorySink {
            bool failNext = false;
            bool append(std::span<const std::uint8_t> bytes,
                        std::uint32_t firstFrame) noexcept override {
                if (failNext) return false;
                return MemorySink::append(bytes, firstFrame);
            }
        };
        auto programme = std::make_unique<FailingMemorySink>();
        auto host = std::make_unique<FailingMemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        const auto roster = programmeHost();
        const std::array<TrackKind, 2> kinds{TrackKind::Programme, TrackKind::Host};
        const ClockDomain domain{73, true};
        check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                                  "retry-producer-writer-1", 1})
                  .ok,
              "retry-pw: generation 1 arms");
        const std::array<SinkBinding, 2> bindings1{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        check(take.bindSinks(bindings1, "retry-producer-writer-1", 1).ok,
              "retry-pw: generation 1 sinks bind");
        const auto [begin1, ticket1Opt] = take.begin(1);
        check(begin1.ok && ticket1Opt.has_value() && staging.start(1, *ticket1Opt),
              "retry-pw: generation 1 begins and staging starts");
        const TakeTicket ticket1 = *ticket1Opt;
        SameClockStemAssembler assembler1(staging, take, 8, 4);
        fw::test::SameClockSyntheticBlockProducer producer1(assembler1);
        StagingWriterAdapter writer1(staging, take);
        check(producer1.bind(1, ticket1, domain, roster) && writer1.bind(ticket1),
              "retry-pw: generation 1 producer and writer bind");
        std::array<std::array<Frame, 4>, 2> blocks{};
        for (std::size_t t = 0; t < 2; ++t)
            for (std::size_t i = 0; i < 4; ++i)
                blocks[t][i] = Frame{0.1f + static_cast<float>(t) * 0.2f +
                                         static_cast<float>(i) * 0.01f,
                                     -0.05f - static_cast<float>(i) * 0.01f};
        const std::array<fw::test::CaptureTrackBlock, 2> batch{{
            fw::test::CaptureTrackBlock{TrackKind::Programme, blocks[0]},
            fw::test::CaptureTrackBlock{TrackKind::Host, blocks[1]}}};
        const std::array<bool, 2> unmuted{{false, false}};
        check(producer1.pushBlock(ticket1, domain, batch, 0, 4, unmuted).committed &&
                  writer1.pumpOnce().ok,
              "retry-pw: first block commits and writes");
        host->failNext = true;
        check(producer1.pushBlock(ticket1, domain, batch, 4, 4, unmuted).committed,
              "retry-pw: second block stages before sink failure");
        const WriterResult failed = writer1.pumpOnce();
        check(!failed.ok && failed.error == WriterError::sink &&
                  take.status().phase == CoordinatorPhase::failed &&
                  take.status().committedFrames == 4 &&
                  take.status().multi.has_value() && take.status().multi->recovered,
              "retry-pw: sink failure seals the common prefix and fails the take");
        check(writer1.requestAbort(StagingAbortReason::interrupted) &&
                  producer1.stop().ok && writer1.completeAbort().ok &&
                  writer1.phase() == WriterPhase::failed &&
                  staging.status().phase == StagingPhase::aborted &&
                  take.stop().ok && take.phase() == CoordinatorPhase::idle,
              "retry-pw: producer/writer handshake recycles staging and coordinator");
        const auto oldProgrammeAppends = programme->appends.size();
        const auto oldProgrammeSeals = programme->seals;
        const auto oldHostAppends = host->appends.size();
        const auto oldHostSeals = host->seals;

        auto nextProgramme = std::make_unique<MemorySink>();
        auto nextHost = std::make_unique<MemorySink>();
        check(take.arm(ArmRequest{TakeSource::LocalForeground, true, roster,
                                  "retry-producer-writer-2", 2})
                  .ok,
              "retry-pw: generation 2 arms on recycled coordinator");
        const std::array<SinkBinding, 2> bindings2{{
            SinkBinding{TrackKind::Programme, nextProgramme.get()},
            SinkBinding{TrackKind::Host, nextHost.get()}}};
        check(take.bindSinks(bindings2, "retry-producer-writer-2", 2).ok,
              "retry-pw: generation 2 sinks bind");
        const auto [begin2, ticket2Opt] = take.begin(2);
        check(begin2.ok && ticket2Opt.has_value() && staging.start(2, *ticket2Opt),
              "retry-pw: generation 2 restarts staging");
        const TakeTicket ticket2 = *ticket2Opt;
        SameClockStemAssembler assembler2(staging, take, 8, 4);
        fw::test::SameClockSyntheticBlockProducer producer2(assembler2);
        StagingWriterAdapter writer2(staging, take);
        check(producer2.bind(2, ticket2, domain, roster) && writer2.bind(ticket2),
              "retry-pw: generation 2 producer and writer bind cleanly");
        check(producer2.pushBlock(ticket2, domain, batch, 0, 4, unmuted).committed &&
                  writer2.pumpOnce().ok && producer2.stop().ok &&
                  writer2.drainAndFinish().ok &&
                  writer2.phase() == WriterPhase::finished &&
                  take.status().phase == CoordinatorPhase::complete &&
                  take.status().generation == 2 &&
                  take.status().committedFrames == 4 &&
                  programme->appends.size() == oldProgrammeAppends &&
                  programme->seals == oldProgrammeSeals &&
                  host->appends.size() == oldHostAppends &&
                  host->seals == oldHostSeals &&
                  nextProgramme->appends.size() == 1 && nextHost->appends.size() == 1 &&
                  nextProgramme->seals.size() == 1 && nextProgramme->seals[0] == 4 &&
                  nextHost->seals.size() == 1 && nextHost->seals[0] == 4,
              "retry-pw: retry completes while old failed-take artifacts stay unchanged");
        (void)kinds;
    }
}

void preparedControlLifecycleCoversFailuresTerminalAndNextTakeReset() {
    using namespace fw::multitrack_control;
    const auto roster = programmeHost();
    const ClockDomain domain{81, true};

    // Pre-provision validation/arm failures own no files/sinks and
    // leave the coordinator idle. A valid arm is prepared-but-not-running:
    // no sink is touched and callback handoff is refused until activation.
    {
        auto programme = std::make_unique<MemorySink>();
        auto host = std::make_unique<MemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        SameClockStemAssembler assembler(staging, take, 8, 4);
        SameClockBlockOwner owner(assembler);
        StagingWriterAdapter writer(staging, take);
        check(!validatePreparedControl(0, 4, 4, roster).ok &&
                  !validatePreparedControl(8, 0, 4, roster).ok &&
                  !validatePreparedControl(8, 4, 0, roster).ok,
              "lifecycle: invalid geometry is rejected before any object changes");
        const auto badDestination = armPreparedTake(take, roster, "../escape", 1);
        check(!badDestination.ok &&
                  badDestination.error == PreparedTakeError::destination_rejected &&
                  badDestination.rolledBack && take.phase() == CoordinatorPhase::idle,
              "lifecycle: destination rejection leaves an idle coordinator");
        const auto wrongGeneration = armPreparedTake(take, roster, "lifecycle-wrong-gen", 2);
        check(!wrongGeneration.ok && wrongGeneration.error == PreparedTakeError::arm_rejected &&
                  wrongGeneration.rolledBack && take.phase() == CoordinatorPhase::idle,
              "lifecycle: arm rejection consumes no generation and stays idle");
        const auto armed = armPreparedTake(take, roster, "lifecycle-armed", 1);
        check(armed.ok && !armed.rolledBack && take.phase() == CoordinatorPhase::armed &&
                  staging.status().phase == StagingPhase::idle &&
                  owner.status().phase == OwnerPhase::idle && writer.phase() == WriterPhase::idle &&
                  programme->appends.empty() && host->appends.empty() &&
                  programme->seals.empty() && host->seals.empty() &&
                  !callbackHandoffReady(take, staging, owner, writer, 1, TakeTicket{}, domain),
              "lifecycle: prepared-but-not-running owns no sink and is not handoff-ready");
        check(take.stop().ok && take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::idle &&
                  programme->seals.empty() && host->seals.empty(),
              "lifecycle: abandoning an armed take resets the coordinator without touching sinks");
        check(armPreparedTake(take, roster, "lifecycle-invalid-activation", 2).ok,
              "lifecycle: next prepared take arms after reset");
        const PreparedActivation invalid{roster, std::span<const SinkBinding>{},
                                         "lifecycle-invalid-activation", 2, domain};
        const auto failed = activatePreparedTake(take, staging, owner, writer, invalid);
        check(!failed.ok && failed.error == PreparedTakeError::invalid_parameters &&
                  failed.rolledBack && take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::idle &&
                  owner.status().phase == OwnerPhase::idle && writer.phase() == WriterPhase::idle &&
                  programme->appends.empty() && host->appends.empty() &&
                  programme->seals.empty() && host->seals.empty(),
              "lifecycle: invalid activation rolls back the armed coordinator only");
    }

    // Bind rejection happens before any MultiTrack/sink binding exists.
    {
        auto programme = std::make_unique<MemorySink>();
        auto host = std::make_unique<MemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        SameClockStemAssembler assembler(staging, take, 8, 4);
        SameClockBlockOwner owner(assembler);
        StagingWriterAdapter writer(staging, take);
        check(armPreparedTake(take, roster, "lifecycle-bind-ok", 1).ok,
              "lifecycle-bind: prepared take arms");
        const std::array<SinkBinding, 2> bindings{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        const PreparedActivation wrongDestination{roster, bindings,
                                                  "lifecycle-bind-wrong", 1, domain};
        const auto failed =
            activatePreparedTake(take, staging, owner, writer, wrongDestination);
        check(!failed.ok && failed.error == PreparedTakeError::bind_rejected &&
                  failed.rolledBack && take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::idle &&
                  owner.status().phase == OwnerPhase::idle && writer.phase() == WriterPhase::idle &&
                  programme->appends.empty() && host->appends.empty() &&
                  programme->seals.empty() && host->seals.empty(),
              "lifecycle-bind: rejected binding rolls back coordinator without touching sinks");
    }

    // Staging start failure occurs after begin bound the sinks; rollback
    // stops the coordinator and seals the bound sinks once at prefix 0.
    {
        auto programme = std::make_unique<MemorySink>();
        auto host = std::make_unique<MemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        SameClockStemAssembler assembler(staging, take, 8, 4);
        SameClockBlockOwner owner(assembler);
        StagingWriterAdapter writer(staging, take);
        const TakeTicket prior{1, 1, 9999};
        check(staging.start(1, prior) &&
                  staging.requestAbort(prior, StagingAbortReason::interrupted),
              "lifecycle-start: staging pre-bound to a prior generation");
        staging.producerStop();
        check(staging.completeAbort(prior) &&
                  staging.status().phase == StagingPhase::aborted,
              "lifecycle-start: prior staging is terminal before activation");
        check(armPreparedTake(take, roster, "lifecycle-start", 1).ok,
              "lifecycle-start: prepared take arms");
        const std::array<SinkBinding, 2> bindings{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        const PreparedActivation activation{roster, bindings, "lifecycle-start", 1, domain};
        const auto failed = activatePreparedTake(take, staging, owner, writer, activation);
        check(!failed.ok && failed.error == PreparedTakeError::staging_start_failed &&
                  failed.rolledBack && take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::aborted &&
                  owner.status().phase == OwnerPhase::idle && writer.phase() == WriterPhase::idle &&
                  programme->appends.empty() && host->appends.empty() &&
                  programme->seals.size() == 1 && programme->seals[0] == 0 &&
                  host->seals.size() == 1 && host->seals[0] == 0,
              "lifecycle-start: start failure resets coordinator and seals bound sinks once");
    }

    // Owner bind failure aborts the started staging and resets the
    // coordinator; the failed owner stays idle.
    {
        auto programme = std::make_unique<MemorySink>();
        auto host = std::make_unique<MemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        SameClockStemAssembler assembler(staging, take, 8, 4);
        SameClockBlockOwner owner(assembler);
        StagingWriterAdapter writer(staging, take);
        check(armPreparedTake(take, roster, "lifecycle-owner-bind", 1).ok,
              "lifecycle-owner: prepared take arms");
        const std::array<SinkBinding, 2> bindings{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        const PreparedActivation activation{roster, bindings, "lifecycle-owner-bind", 1,
                                            ClockDomain{82, false}};
        const auto failed = activatePreparedTake(take, staging, owner, writer, activation);
        check(!failed.ok && failed.error == PreparedTakeError::owner_bind_failed &&
                  failed.rolledBack && take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::aborted &&
                  owner.status().phase == OwnerPhase::idle && writer.phase() == WriterPhase::idle &&
                  programme->appends.empty() && host->appends.empty() &&
                  programme->seals.size() == 1 && programme->seals[0] == 0 &&
                  host->seals.size() == 1 && host->seals[0] == 0,
              "lifecycle-owner: untrusted domain aborts staging and resets coordinator");
    }

    // Writer bind failure happens after owner bind succeeded. Rollback
    // must also quiesce that owner so no open owner remains on aborted
    // staging, while leaving the pre-existing writer binding untouched.
    {
        auto oldProgramme = std::make_unique<MemorySink>();
        auto oldHost = std::make_unique<MemorySink>();
        auto programme = std::make_unique<MemorySink>();
        auto host = std::make_unique<MemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        SameClockStemAssembler assembler(staging, take, 8, 4);
        SameClockBlockOwner owner(assembler);
        StagingWriterAdapter writer(staging, take);
        check(armPreparedTake(take, roster, "lifecycle-writer-old", 1).ok,
              "lifecycle-writer: prior take arms");
        const std::array<SinkBinding, 2> oldBindings{{
            SinkBinding{TrackKind::Programme, oldProgramme.get()},
            SinkBinding{TrackKind::Host, oldHost.get()}}};
        check(take.bindSinks(oldBindings, "lifecycle-writer-old", 1).ok,
              "lifecycle-writer: prior sinks bind");
        const auto [oldBegin, oldTicketOpt] = take.begin(1);
        check(oldBegin.ok && oldTicketOpt.has_value(), "lifecycle-writer: prior take begins");
        const TakeTicket oldTicket = *oldTicketOpt;
        check(staging.start(1, oldTicket) && writer.bind(oldTicket),
              "lifecycle-writer: prior writer binds and stays bound");
        check(staging.requestAbort(oldTicket, StagingAbortReason::interrupted),
              "lifecycle-writer: prior staging closes");
        staging.producerStop();
        check(staging.completeAbort(oldTicket) && take.stop().ok &&
                  take.phase() == CoordinatorPhase::idle,
              "lifecycle-writer: prior take resets for a new generation");
        check(armPreparedTake(take, roster, "lifecycle-writer-fail", 2).ok,
              "lifecycle-writer: new take arms without reusing the old writer");
        const std::array<SinkBinding, 2> bindings{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        const PreparedActivation activation{roster, bindings, "lifecycle-writer-fail", 2, domain};
        const auto failed = activatePreparedTake(take, staging, owner, writer, activation);
        check(!failed.ok && failed.error == PreparedTakeError::writer_bind_failed &&
                  failed.rolledBack && take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::aborted &&
                  owner.status().phase == OwnerPhase::aborted &&
                  owner.status().lastError == OwnerError::abort_pending &&
                  writer.phase() == WriterPhase::bound && writer.ticket() == oldTicket &&
                  programme->appends.empty() && host->appends.empty() &&
                  programme->seals.size() == 1 && programme->seals[0] == 0 &&
                  host->seals.size() == 1 && host->seals[0] == 0,
              "lifecycle-writer: failed writer bind quiesces owner and resets coordinator");
    }

    // Successful activation is handoff-ready before any callback; a
    // terminal drained take exposes read-only terminal status, rejects
    // revival, and resets staging/coordinator for a clean next take
    // driven through the real capture producer/writer/assembler code.
    {
        auto programme = std::make_unique<MemorySink>();
        auto host = std::make_unique<MemorySink>();
        MultiTrackTakeCoordinator take(8);
        MultiTrackStaging staging(4, 2, 8, 4);
        SameClockStemAssembler assembler(staging, take, 8, 4);
        SameClockBlockOwner owner(assembler);
        StagingWriterAdapter writer(staging, take);
        check(armPreparedTake(take, roster, "lifecycle-success-1", 1).ok,
              "lifecycle-success: take arms");
        const std::array<SinkBinding, 2> bindings{{
            SinkBinding{TrackKind::Programme, programme.get()},
            SinkBinding{TrackKind::Host, host.get()}}};
        const PreparedActivation activation{roster, bindings, "lifecycle-success-1", 1, domain};
        const auto active = activatePreparedTake(take, staging, owner, writer, activation);
        check(active.ok && !active.rolledBack &&
                  take.phase() == CoordinatorPhase::running &&
                  staging.status().phase == StagingPhase::open && staging.status().nextFrame == 0 &&
                  owner.status().phase == OwnerPhase::open && writer.phase() == WriterPhase::bound &&
                  programme->appends.empty() && host->appends.empty() &&
                  programme->seals.empty() && host->seals.empty(),
              "lifecycle-success: activation binds all controls before any sink write");
        const TakeTicket ticket = take.currentTicket();
        check(ticket.valid() &&
                  callbackHandoffReady(take, staging, owner, writer, 1, ticket, domain),
              "lifecycle-success: fully activated take is allocation-free handoff-ready");
        std::array<std::array<std::uint8_t, 4 * 8>, 2> bytes{};
        for (std::size_t t = 0; t < bytes.size(); ++t)
            for (std::size_t i = 0; i < bytes[t].size(); ++i)
                bytes[t][i] = static_cast<std::uint8_t>(0x23 + t * 71 + i * 3);
        const std::array<OutputBlock, 2> outputs{{
            OutputBlock{TrackKind::Programme,
                        std::span<const std::uint8_t>(bytes[0].data(), bytes[0].size())},
            OutputBlock{TrackKind::Host,
                        std::span<const std::uint8_t>(bytes[1].data(), bytes[1].size())}}};
        check(owner.submit(ticket, domain, outputs, 0, 4).committed &&
                  writer.pumpOnce().hadBlock &&
                  take.status().phase == CoordinatorPhase::running,
              "lifecycle-success: one coherent callback commits and pumps once");
        check(owner.stop().ok && writer.drainAndFinish().ok &&
                  writer.phase() == WriterPhase::finished &&
                  take.status().phase == CoordinatorPhase::complete &&
                  take.status().committedFrames == 4 &&
                  take.status().boundTrackCount == 2 &&
                  take.status().boundDestination == "lifecycle-success-1" &&
                  !take.status().ticket.valid() &&
                  programme->appends.size() == 1 && host->appends.size() == 1 &&
                  programme->seals.size() == 1 && programme->seals[0] == 4 &&
                  host->seals.size() == 1 && host->seals[0] == 4,
              "lifecycle-success: explicit stop and writer ack finish terminal take");
        const CoordinatorStatus beforeStatus = take.status();
        const CoordinatorStatus afterStatus = take.status();
        check(beforeStatus.phase == afterStatus.phase &&
                  beforeStatus.committedFrames == afterStatus.committedFrames &&
                  beforeStatus.boundDestination == afterStatus.boundDestination &&
                  !owner.submit(ticket, domain, outputs, 4, 4).ok &&
                  owner.status().phase == OwnerPhase::stopped &&
                  !writer.drainAndFinish().ok && writer.phase() == WriterPhase::finished &&
                  take.status().phase == CoordinatorPhase::complete,
              "lifecycle-success: terminal status is read-only and revival is refused");
        check(take.stop().ok && take.phase() == CoordinatorPhase::idle &&
                  staging.status().phase == StagingPhase::closed &&
                  programme->appends.size() == 1 && host->appends.size() == 1,
              "lifecycle-success: reset after terminal drain keeps old sink artifacts untouched");

        // Fresh next-take objects over the recycled staging/coordinator,
        // driven by the real capture producer (provider), writer and
        // assembler implementation instead of the owner facade.
        auto nextProgramme = std::make_unique<MemorySink>();
        auto nextHost = std::make_unique<MemorySink>();
        SameClockStemAssembler assembler2(staging, take, 8, 4);
        fw::test::SameClockSyntheticBlockProducer producer2(assembler2);
        StagingWriterAdapter writer2(staging, take);
        check(armPreparedTake(take, roster, "lifecycle-success-2", 2).ok,
              "lifecycle-next: recycled take arms generation 2");
        const std::array<SinkBinding, 2> nextBindings{{
            SinkBinding{TrackKind::Programme, nextProgramme.get()},
            SinkBinding{TrackKind::Host, nextHost.get()}}};
        check(take.bindSinks(nextBindings, "lifecycle-success-2", 2).ok,
              "lifecycle-next: next sinks bind");
        const auto [nextBegin, nextTicketOpt] = take.begin(2);
        check(nextBegin.ok && nextTicketOpt.has_value() &&
                  staging.start(2, *nextTicketOpt) &&
                  producer2.bind(2, *nextTicketOpt, domain, roster) &&
                  writer2.bind(*nextTicketOpt),
              "lifecycle-next: real provider/writer/assembler bind the new generation");
        const TakeTicket ticket2 = *nextTicketOpt;
        std::array<std::array<Frame, 4>, 2> frames{};
        for (std::size_t t = 0; t < frames.size(); ++t)
            for (std::size_t i = 0; i < 4; ++i)
                frames[t][i] = Frame{0.11f + static_cast<float>(t) * 0.2f +
                                         static_cast<float>(i) * 0.01f,
                                     -0.07f - static_cast<float>(i) * 0.02f};
        const std::array<fw::test::CaptureTrackBlock, 2> batch{{
            fw::test::CaptureTrackBlock{TrackKind::Programme, frames[0]},
            fw::test::CaptureTrackBlock{TrackKind::Host, frames[1]}}};
        const std::array<bool, 2> unmuted{{false, false}};
        check(producer2.pushBlock(ticket2, domain, batch, 0, 4, unmuted).committed &&
                  writer2.pumpOnce().hadBlock && producer2.stop().ok &&
                  writer2.drainAndFinish().ok &&
                  writer2.phase() == WriterPhase::finished &&
                  take.status().phase == CoordinatorPhase::complete &&
                  take.status().generation == 2 &&
                  take.status().committedFrames == 4 &&
                  take.status().boundDestination == "lifecycle-success-2" &&
                  nextProgramme->appends.size() == 1 && nextHost->appends.size() == 1 &&
                  nextProgramme->seals.size() == 1 && nextProgramme->seals[0] == 4 &&
                  nextHost->seals.size() == 1 && nextHost->seals[0] == 4 &&
                  programme->appends.size() == 1 && programme->seals[0] == 4,
              "lifecycle-next: explicit provider stop -> writer ack completes next take");
    }
}

} // namespace

int main() {
    try {
        mixerCallbackSubmitsOneCompleteCoherentBlock();
        structuralRejectionsPreserveRetryAndAcceptIndependentSilence();
        ownerStopAbortFullAndReadbackStateMapping();
        oneSourceMultiTapRequiresExplicitBoundedCanonicalCopy();
        lateGapAndMixedClockRejectedWithoutFabricatingFrames();
        preparationAllocationFailurePreservesOldTakeAndNeedsNewToken();
        stalledWriterKeepsOwnerSubmitAllocationFreeAndExplicitlyFull();
        boundedSyntheticCopyByteCountForOneTwoThreeTracks();
        preparedHandoffGateRollbackAndProducerWriterRetry();
        preparedControlLifecycleCoversFailuresTerminalAndNextTakeReset();
        std::cout << "same_clock_block_owner: one-callback coherent block facade ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Failed: " << error.what() << '\n';
        return 1;
    }
}
