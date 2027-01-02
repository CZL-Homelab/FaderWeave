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
#include "audio/multitrack_writer.hpp"
#include "audio/same_clock_block_owner.hpp"
#include "multitrack_capture_seam.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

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

class MemorySink final : public MultiTrackSink {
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

} // namespace

int main() {
    try {
        mixerCallbackSubmitsOneCompleteCoherentBlock();
        structuralRejectionsPreserveRetryAndAcceptIndependentSilence();
        std::cout << "same_clock_block_owner: one-callback coherent block facade ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Failed: " << error.what() << '\n';
        return 1;
    }
}
