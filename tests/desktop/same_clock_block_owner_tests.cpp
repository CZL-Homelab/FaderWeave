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

} // namespace

int main() {
    try {
        mixerCallbackSubmitsOneCompleteCoherentBlock();
        std::cout << "same_clock_block_owner: one-callback coherent block facade ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Failed: " << error.what() << '\n';
        return 1;
    }
}
