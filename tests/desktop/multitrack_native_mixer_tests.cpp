// SPDX-License-Identifier: AGPL-3.0-only
// End-to-end synthetic acceptance: real fw::Mixer -> MultiTrackStaging
// -> StagingWriterAdapter -> MultiTrackTakeCoordinator -> in-memory
// sinks. No devices, no files, no real audio, no host wiring, no
// CMake change. Compile directly (single job), linking the same
// fw_mix sources and multitrack.cpp as the existing desktop tests:
//   g++ -std=c++20 -pthread -Iapps/native tests/desktop/multitrack_native_mixer_tests.cpp
//     apps/native/audio/mixer.cpp apps/native/audio/effects.cpp
//     apps/native/audio/programme.cpp apps/native/audio/audition.cpp
//     apps/native/audio/ambience.cpp apps/native/audio/short_ir.cpp
//     apps/native/audio/true_peak.cpp apps/native/audio/multitrack.cpp
//     -o multitrack_native_mixer_tests
//
// The original two-output case uses input 0 -> output 0 and
// input 1 -> output 1, labelled Programme and Host. The
// three-track cases below use input 2 -> output 2 as well,
// labelled Guest. All three labels are purely test TrackKinds
// for explicitly reviewed synthetic stems; no real source or
// real person is claimed.
// Each rendered period block is serialized as stereo float32
// (bytesPerFrame = 8) exactly as render() produced it -- post
// Timeline FIFO, gain slew and per-output limiter -- and pushed
// through the real staging/writer/coordinator path. The assembler
// cases at the end feed the same rendered blocks to the real
// SameClockStemAssembler in varying chunk order under one
// explicitly asserted shared (synthetic) clock domain; that is a
// single-shared-clock synthetic check only and claims no
// cross-device / cross-clock synchronisation or hard-realtime
// safety.
#include "audio/mixer.hpp"
#include "audio/multitrack_assembler.hpp"
#include "audio/multitrack_writer.hpp"
#include "multitrack_capture_seam.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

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

struct AppendRecord {
    std::vector<std::uint8_t> bytes;
    std::uint32_t firstFrame = 0;
};

class MemorySink final : public MultiTrackSink {
public:
    std::vector<AppendRecord> appends;
    std::vector<std::uint32_t> seals;
    std::size_t failOnCall = 0; // 0 means never fail; the attempt is still recorded.
    std::size_t calls = 0;
    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        ++calls;
        appends.push_back(AppendRecord{std::vector<std::uint8_t>(bytes.begin(), bytes.end()), firstFrame});
        return failOnCall == 0 || calls != failOnCall;
    }
    bool seal(std::uint32_t committed) noexcept override {
        seals.push_back(committed);
        return true;
    }
};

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
std::array<TakeTrack, 3> programmeHostGuest() {
    return {TakeTrack::reviewedTrack(TrackKind::Programme),
            TakeTrack::reviewedTrack(TrackKind::Host),
            TakeTrack::reviewedTrack(TrackKind::Guest)};
}
bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t b) { return b == 0; });
}

// Bit-exact serialization of one rendered stereo block through the
// shared capture seam: the sink must receive exactly what render()
// produced, byte for byte, in canonical little-endian float32.
std::vector<std::uint8_t> serialize(const std::array<Frame, period>& block) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(period) * 8);
    const auto packed = fw::test::packStereoFloat32LE(block, bytes);
    check(packed.ok && packed.error == fw::test::FramePackError::none &&
              packed.packedBytes == bytes.size(),
          "capture seam packs the rendered stereo block");
    return bytes;
}
float peakOf(const std::array<Frame, period>& block) {
    float peak = 0;
    for (const Frame& f : block) peak = std::max(peak, std::max(std::abs(f.l), std::abs(f.r)));
    return peak;
}

// Distinct, frame-varying synthetic inputs. Programme sits left-heavy,
// Host right-heavy and negative, so a swapped or duplicated payload
// is visible at every byte. Amplitudes stay below the limiter
// ceiling except where a caller explicitly drives a loud block.
void fillPattern(std::array<Frame, period>& block, TrackKind kind, std::uint64_t base) {
    for (std::size_t i = 0; i < period; ++i) {
        const double t = static_cast<double>(base + i) / static_cast<double>(rate);
        if (kind == TrackKind::Programme) {
            block[i] = {0.30f + 0.10f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 220.0 * t)),
                        0.12f + 0.04f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 330.0 * t + 1.0))};
        } else if (kind == TrackKind::Host) {
            block[i] = {-0.22f + 0.08f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 440.0 * t + 2.0)),
                        -0.28f - 0.06f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 110.0 * t))};
        } else { // Guest: a third, independently shaped synthetic signal.
            block[i] = {0.16f + 0.07f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 660.0 * t + 0.5)),
                        -0.06f + 0.09f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 880.0 * t + 2.5))};
        }
    }
}

struct Rendered {
    std::array<Frame, period> programme{};
    std::array<Frame, period> host{};
};

// One capture+render tick on the two-output mixer. Input 0 feeds
// only output 0 (Programme), input 1 only output 1 (Host).
class TwoOutputRender {
public:
    explicit TwoOutputRender() : mixer_(std::make_unique<Mixer>()) {
        Matrix m;
        m.inputs = 2;
        m.outputs = 2;
        m.sends[0][0] = {1, 1};
        m.sends[1][1] = {1, 1};
        mixer_->apply(m);
    }
    Rendered tick(std::uint64_t base, bool loudProgramme = false) {
        std::array<Frame, period> in0, in1;
        if (loudProgramme) in0.fill({1.5f, -1.5f}); // Above the -1 dBFS limiter ceiling.
        else fillPattern(in0, TrackKind::Programme, base);
        fillPattern(in1, TrackKind::Host, base);
        mixer_->capture(0, in0);
        mixer_->capture(1, in1);
        Rendered out;
        mixer_->render(0, out.programme);
        mixer_->render(1, out.host);
        return out;
    }
    Meters readMeters() { return mixer_->readMeters(); }

private:
    std::unique_ptr<Mixer> mixer_; // Heap: Mixer carries 8192-frame FIFOs / FX history.
};

struct Rendered3 {
    std::array<Frame, period> programme{};
    std::array<Frame, period> host{};
    std::array<Frame, period> guest{};
};

// One capture+render tick on the three-output mixer. Input 0 feeds
// only output 0 (Programme), input 1 only output 1 (Host), input 2
// only output 2 (Guest): no cross-feeds, so each rendered block is
// that input's own synthetic signal through the same Mixer.
class ThreeOutputRender {
public:
    explicit ThreeOutputRender() : mixer_(std::make_unique<Mixer>()) {
        Matrix m;
        m.inputs = 3;
        m.outputs = 3;
        m.sends[0][0] = {1, 1};
        m.sends[1][1] = {1, 1};
        m.sends[2][2] = {1, 1};
        mixer_->apply(m);
    }
    Rendered3 tick(std::uint64_t base) {
        std::array<Frame, period> in0, in1, in2;
        fillPattern(in0, TrackKind::Programme, base);
        fillPattern(in1, TrackKind::Host, base);
        fillPattern(in2, TrackKind::Guest, base);
        mixer_->capture(0, in0);
        mixer_->capture(1, in1);
        mixer_->capture(2, in2);
        Rendered3 out;
        mixer_->render(0, out.programme);
        mixer_->render(1, out.host);
        mixer_->render(2, out.guest);
        return out;
    }
    Meters readMeters() { return mixer_->readMeters(); }

private:
    std::unique_ptr<Mixer> mixer_; // Heap: Mixer carries 8192-frame FIFOs / FX history.
};

// Arm (explicit local-foreground owner approval only), bind sinks in
// plan order, begin, and start staging on the issued ticket -- the
// reviewed order used by the writer tests, now generation-aware.
TakeTicket runningTake(MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
                       MemorySink& programme, MemorySink& host, const char* destination,
                       std::uint64_t generation) {
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, programmeHost(), destination, generation}).ok,
          "local foreground confirmed arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host}}),
                         destination, generation).ok, "sink roster binds in plan order");
    const auto [beginResult, ticketOpt] = take.begin(generation);
    check(beginResult.ok && ticketOpt.has_value(), "begin issues the ticket");
    check(staging.start(generation, *ticketOpt), "staging starts on the issued ticket");
    return *ticketOpt;
}

TakeTicket runningThreeTake(MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
                            MemorySink& programme, MemorySink& host, MemorySink& guest,
                            const char* destination, std::uint64_t generation) {
    check(take.arm(ArmRequest{TakeSource::LocalForeground, true, programmeHostGuest(), destination, generation}).ok,
          "three-track local foreground confirmed arm");
    check(take.bindSinks(bindings({SinkBinding{TrackKind::Programme, &programme},
                                   SinkBinding{TrackKind::Host, &host},
                                   SinkBinding{TrackKind::Guest, &guest}}),
                         destination, generation).ok, "three sinks bind in plan order");
    const auto [beginResult, ticketOpt] = take.begin(generation);
    check(beginResult.ok && ticketOpt.has_value(), "three-track begin issues the ticket");
    check(staging.start(generation, *ticketOpt), "three-track staging starts on the issued ticket");
    return *ticketOpt;
}

void happyPathPostLimiterVerbatimMutedBlockAndFinish() {
    auto render = std::make_unique<TwoOutputRender>();
    // Silent pre-roll: the Timeline FIFO needs its reserve before
    // priming, so the first rendered block must be exactly zero.
    const Rendered pre = render->tick(0);
    check(peakOf(pre.programme) == 0 && peakOf(pre.host) == 0, "silent FIFO pre-roll");

    // Warm up through pre-roll and the 5 ms gain slew so recorded
    // blocks are steady post-limiter output.
    for (std::uint64_t n = 1; n <= 4; ++n) (void)render->tick(n * period);
    (void)render->readMeters();

    MemorySink programme, host; // Declared first so they outlive the coordinator.
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(8, 2, 8, period);
    const TakeTicket ticket = runningTake(*take, *staging, programme, host, "native-mixer-1", 1);
    StagingWriterAdapter adapter(*staging, *take);
    check(adapter.bind(ticket), "adapter binds the running ticket");

    // Block sequence: normal, Host-muted snapshot, normal, and a
    // loud Programme capture (the FIFO flush below proves the
    // limiter engages; every recorded block is still verbatim).
    std::vector<std::vector<std::uint8_t>> wantP, wantH;
    const std::array<std::array<bool, 2>, 4> mutes{{{false, false}, {false, true}, {false, false}, {false, false}}};
    for (std::uint64_t b = 0; b < 4; ++b) {
        const Rendered r = render->tick((5 + b) * period, b == 3);
        check(peakOf(r.programme) <= 0.89125094f + 1e-6f && peakOf(r.host) <= 0.89125094f + 1e-6f,
              "post-limiter block never exceeds the ceiling");
        const auto pBytes = serialize(r.programme), hBytes = serialize(r.host);
        wantP.push_back(pBytes);
        wantH.push_back(hBytes);
        const StagingError enq = staging->tryEnqueue(ticket, framesOf({&pBytes, &hBytes}),
                                                     period, static_cast<std::uint32_t>(b * period), mutes[b]);
        check(enq == StagingError::none, "enqueue rendered block");
        const WriterResult pumped = adapter.pumpOnce();
        check(pumped.ok && pumped.hadBlock, "pump rendered block");
    }

    // The FIFO reserves two blocks, so the loud block reaches the
    // renderer two ticks after capture. Flush it through with
    // normal blocks and observe the limiter flag on the tick it
    // actually renders; the recorded sink blocks are unaffected.
    bool sawLimited = false;
    for (std::uint64_t n = 9; n <= 10; ++n) {
        (void)render->tick(n * period);
        sawLimited |= render->readMeters().limited[0];
    }
    check(sawLimited, "loud block engages the Programme limiter once flushed through the FIFO");

    staging->producerStop();
    check(adapter.drainAndFinish().ok, "drain and finish after producer stop");
    check(adapter.phase() == WriterPhase::finished && take->status().phase == CoordinatorPhase::complete,
          "take completes only after the ring closed");

    check(programme.appends.size() == 4 && host.appends.size() == 4, "both sinks saw all four blocks");
    for (std::size_t b = 0; b < 4; ++b) {
        check(programme.appends[b].firstFrame == b * period && host.appends[b].firstFrame == b * period,
              "tracks share the identical frame prefix per block");
        check(programme.appends[b].bytes == wantP[b], "Programme sink receives the rendered block verbatim");
        if (b == 1) {
            check(host.appends[b].bytes.size() == wantH[b].size() && allZero(host.appends[b].bytes),
                  "muted Host block is zero-filled at identical length");
        } else {
            check(host.appends[b].bytes == wantH[b], "Host sink receives the rendered block verbatim");
        }
    }
    check(programme.seals.size() == 1 && programme.seals[0] == 4 * period &&
              host.seals.size() == 1 && host.seals[0] == 4 * period,
          "each sink sealed exactly once to the common 1920 frames");
    check(!allZero(wantH[2]), "mute does not leak into the following unmuted block");
}

void staleTicketAndStopIsolateGenerations() {
    auto render = std::make_unique<TwoOutputRender>();
    for (std::uint64_t n = 0; n < 4; ++n) (void)render->tick(n * period);

    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(4, 2, 8, period);
    MemorySink p1, h1;
    // Owner authorization is explicit: phone and unconfirmed arms
    // write nothing, and a wrong-generation begin is refused.
    check(take->arm(ArmRequest{TakeSource::Phone, true, programmeHost(), "native-mixer-stale", 1}).error ==
              TakeError::wrong_source, "phone approval rejected");
    check(take->arm(ArmRequest{TakeSource::LocalForeground, false, programmeHost(), "native-mixer-stale", 1}).error ==
              TakeError::unconfirmed, "unconfirmed approval rejected");
    check(p1.appends.empty() && h1.appends.empty(), "rejected arms touch no sink");
    const TakeTicket ticket1 = runningTake(*take, *staging, p1, h1, "native-mixer-stale", 1);
    StagingWriterAdapter oldAdapter(*staging, *take);
    check(oldAdapter.bind(ticket1), "old adapter binds generation 1");

    // One real rendered block under generation 1, then stop.
    const Rendered r = render->tick(4 * period);
    const auto pBytes = serialize(r.programme), hBytes = serialize(r.host);
    const std::array<bool, 2> unmuted{false, false};
    check(staging->tryEnqueue(ticket1, framesOf({&pBytes, &hBytes}), period, 0, unmuted) == StagingError::none,
          "generation 1 enqueue");
    check(oldAdapter.pumpOnce().hadBlock, "generation 1 pump");
    staging->producerStop();
    check(staging->stopDrain(), "producer stop drains the generation 1 ring closed");
    check(staging->status().phase == StagingPhase::closed, "generation 1 ring closed before restart");
    check(take->stop().ok, "owner stop cancels the running take");
    check(p1.seals.size() == 1 && p1.seals[0] == period && h1.seals.size() == 1 && h1.seals[0] == period,
          "stop seals generation 1 sinks once to the committed prefix");

    // Generation 2 with fresh sinks: the old ticket must not leak
    // into it, and the old adapter must not act on it.
    MemorySink p2, h2; // Also outlive the coordinator for this scope.
    const TakeTicket ticket2 = runningTake(*take, *staging, p2, h2, "native-mixer-stale-2", 2);
    check(ticket2.generation == 2 && ticket2.issuer == ticket1.issuer && ticket2.serial != ticket1.serial,
          "new generation carries a fresh ticket");
    const auto stale = staging->tryEnqueue(ticket1, framesOf({&pBytes, &hBytes}), period, 0, unmuted);
    check(stale == StagingError::stale_ticket, "old ticket refused by generation 2 staging");
    check(!oldAdapter.pumpOnce().ok && take->status().phase == CoordinatorPhase::running,
          "stale adapter cannot consume or finish the newer take");
    check(p2.appends.empty() && h2.appends.empty(), "old ticket leaks nothing into generation 2 sinks");

    // Generation 2 runs normally from real rendered blocks.
    StagingWriterAdapter adapter(*staging, *take);
    check(adapter.bind(ticket2), "generation 2 adapter binds");
    const Rendered r2 = render->tick(5 * period);
    const auto p2Bytes = serialize(r2.programme), h2Bytes = serialize(r2.host);
    check(staging->tryEnqueue(ticket2, framesOf({&p2Bytes, &h2Bytes}), period, 0, unmuted) == StagingError::none,
          "generation 2 enqueue");
    staging->producerStop();
    check(adapter.drainAndFinish().ok, "generation 2 finishes");
    check(p2.appends.size() == 1 && p2.appends[0].bytes == p2Bytes && h2.appends[0].bytes == h2Bytes,
          "generation 2 sinks receive their own rendered blocks verbatim");
    check(p1.appends.size() == 1 && h1.appends.size() == 1, "generation 2 writes nothing to generation 1 sinks");
    check(staging->tryEnqueue(ticket2, framesOf({&p2Bytes, &h2Bytes}), period, period, unmuted) !=
              StagingError::none,
          "finished staging accepts no further blocks");
    check(staging->status().phase == StagingPhase::closed, "staging stays closed after finish");
}


void threeTrackHappyPathGuestIndependentSameFrame() {
    auto render = std::make_unique<ThreeOutputRender>();
    const Rendered3 pre = render->tick(0);
    check(peakOf(pre.programme) == 0 && peakOf(pre.host) == 0 && peakOf(pre.guest) == 0,
          "three-output silent FIFO pre-roll");
    for (std::uint64_t n = 1; n <= 4; ++n) (void)render->tick(n * period);
    (void)render->readMeters();

    // Heap-allocated sinks/coordinator/staging (large FIFO/ring storage).
    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(8, 3, 8, period);
    const TakeTicket ticket = runningThreeTake(*take, *staging, *programme, *host, *guest, "native-mixer-3", 1);
    StagingWriterAdapter adapter(*staging, *take);
    check(adapter.bind(ticket), "three-track adapter binds");

    std::vector<std::vector<std::uint8_t>> wantP, wantH, wantG;
    // Block 1 mutes Guest only: the other two must stay verbatim.
    const std::array<std::array<bool, 3>, 4> mutes{{{false, false, false},
                                                   {false, false, true},
                                                   {false, false, false},
                                                   {false, false, false}}};
    for (std::uint64_t b = 0; b < 4; ++b) {
        const Rendered3 r = render->tick((5 + b) * period);
        check(peakOf(r.programme) <= 0.89125094f + 1e-6f && peakOf(r.host) <= 0.89125094f + 1e-6f &&
                  peakOf(r.guest) <= 0.89125094f + 1e-6f,
              "three-track post-limiter block never exceeds the ceiling");
        const auto pBytes = serialize(r.programme), hBytes = serialize(r.host), gBytes = serialize(r.guest);
        check(pBytes != hBytes && pBytes != gBytes && hBytes != gBytes,
              "Guest rendered block is independent of Programme and Host");
        wantP.push_back(pBytes);
        wantH.push_back(hBytes);
        wantG.push_back(gBytes);
        check(staging->tryEnqueue(ticket, framesOf({&pBytes, &hBytes, &gBytes}), period,
                                  static_cast<std::uint32_t>(b * period), mutes[b]) == StagingError::none,
              "enqueue three-track rendered block");
        const WriterResult pumped = adapter.pumpOnce();
        check(pumped.ok && pumped.hadBlock, "pump three-track rendered block");
    }
    staging->producerStop();
    check(adapter.drainAndFinish().ok, "three-track drain and finish");
    check(adapter.phase() == WriterPhase::finished && take->status().phase == CoordinatorPhase::complete,
          "three-track take completes");

    check(programme->appends.size() == 4 && host->appends.size() == 4 && guest->appends.size() == 4,
          "all three sinks saw all four blocks");
    for (std::size_t b = 0; b < 4; ++b) {
        check(programme->appends[b].firstFrame == b * period && host->appends[b].firstFrame == b * period &&
                  guest->appends[b].firstFrame == b * period,
              "all three tracks share the identical frame prefix per block");
        check(programme->appends[b].bytes == wantP[b] && host->appends[b].bytes == wantH[b],
              "Programme and Host receive their rendered blocks verbatim");
        if (b == 1) {
            check(guest->appends[b].bytes.size() == wantG[b].size() && allZero(guest->appends[b].bytes),
                  "muted Guest block is zero-filled at identical length");
        } else {
            check(guest->appends[b].bytes == wantG[b], "Guest receives its own rendered block verbatim");
        }
    }
    check(programme->seals.size() == 1 && programme->seals[0] == 4 * period &&
              host->seals.size() == 1 && host->seals[0] == 4 * period &&
              guest->seals.size() == 1 && guest->seals[0] == 4 * period,
          "all three sinks sealed exactly once to the common 1920 frames");
    check(!allZero(wantG[2]) && guest->appends[2].bytes == wantG[2],
          "Guest mute does not leak into the following unmuted block");
}

void threeTrackSecondBlockFailureSealsCommonPrefix(TrackKind failingKind, const char* destination) {
    // The second (or third) sink refuses its second batch. The core
    // counts only per-track accepted frames, so the partial batch
    // must not advance the common prefix: only the first successful
    // block is committed, every sink seals exactly once to it, and
    // the take is failed -- never complete.
    auto render = std::make_unique<ThreeOutputRender>();
    for (std::uint64_t n = 0; n < 4; ++n) (void)render->tick(n * period);

    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    if (failingKind == TrackKind::Host) host->failOnCall = 2;
    else guest->failOnCall = 2;
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(8, 3, 8, period);
    const TakeTicket ticket = runningThreeTake(*take, *staging, *programme, *host, *guest, destination, 1);
    StagingWriterAdapter adapter(*staging, *take);
    check(adapter.bind(ticket), "failure-case adapter binds");

    const std::array<bool, 3> unmuted{false, false, false};
    std::array<std::vector<std::uint8_t>, 3> first, second;
    for (std::uint64_t b = 0; b < 2; ++b) {
        const Rendered3 r = render->tick((4 + b) * period);
        auto& slot = b == 0 ? first : second;
        slot[0] = serialize(r.programme);
        slot[1] = serialize(r.host);
        slot[2] = serialize(r.guest);
        check(staging->tryEnqueue(ticket, framesOf({&slot[0], &slot[1], &slot[2]}), period,
                                  static_cast<std::uint32_t>(b * period), unmuted) == StagingError::none,
              "failure-case enqueue rendered block");
        const WriterResult pumped = adapter.pumpOnce();
        if (b == 0) {
            check(pumped.ok && pumped.hadBlock, "first block pushes before the failure");
        } else {
            check(!pumped.ok && pumped.error == WriterError::sink && pumped.hadBlock,
                  "second block sink failure is reported on the push");
        }
    }

    // Partial second batch: every sink attempted it (the failing
    // sink records the attempt, then refuses), but per-track
    // written counts differ only where the failure landed.
    check(programme->appends.size() == 2 && host->appends.size() == 2 && guest->appends.size() == 2,
          "all three sinks attempted both rendered blocks");
    for (std::size_t t = 0; t < 3; ++t) {
        const MemorySink* sink = t == 0 ? programme.get() : (t == 1 ? host.get() : guest.get());
        check(sink->appends[0].bytes == first[t] && sink->appends[0].firstFrame == 0,
              "first block verbatim on every track");
        check(sink->appends[1].bytes == second[t] && sink->appends[1].firstFrame == period,
              "second block attempt carries the rendered bytes and shared frame");
    }
    const auto status = take->status();
    check(status.phase == CoordinatorPhase::failed && status.error == CoordinatorError::sink,
          "coordinator failed on the sink error, never complete");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink,
          "writer failed on the sink error");
    check(status.multi.has_value() && status.multi->accepted == period && status.committedFrames == period,
          "common prefix retains only the successful first block");
    check(status.acceptedFrames == 2 * period,
          "gate accepted the batch before the core refused it; core prefix is the truth");
    const std::uint32_t writtenP = status.multi->written[0];
    const std::uint32_t writtenH = status.multi->written[1];
    const std::uint32_t writtenG = status.multi->written[2];
    if (failingKind == TrackKind::Host) {
        check(writtenP == 2 * period && writtenH == period && writtenG == 2 * period,
              "Host failure: only Host's written count stops at the common prefix");
    } else {
        check(writtenP == 2 * period && writtenH == 2 * period && writtenG == period,
              "Guest failure: only Guest's written count stops at the common prefix");
    }
    check(programme->seals.size() == 1 && programme->seals[0] == period &&
              host->seals.size() == 1 && host->seals[0] == period &&
              guest->seals.size() == 1 && guest->seals[0] == period,
          "every sink sealed exactly once to the one-block common prefix");

    // No finish after a sink failure, and no extra seal.
    check(!adapter.drainAndFinish().ok, "finish is blocked after the sink failure");
    check(programme->seals.size() == 1 && host->seals.size() == 1 && guest->seals.size() == 1,
          "blocked finish adds no seal");
    check(staging->status().phase == StagingPhase::open, "staging still open after the push failure");

    // Proper writer/producer ack: request only, no seal; completion
    // must wait for the genuine producerStop() ack, then the
    // staging closes without sealing the coordinator a second time.
    check(adapter.requestAbort(StagingAbortReason::interrupted), "writer requests abort from failed");
    check(!adapter.completeAbort().ok, "completeAbort waits for the producer ack");
    check(staging->status().phase == StagingPhase::aborting && programme->seals.size() == 1,
          "pending abort seals nothing");
    staging->producerStop();
    check(adapter.completeAbort().ok, "producer ack completes the staging close from failed");
    check(adapter.phase() == WriterPhase::failed && adapter.error() == WriterError::sink &&
              take->status().phase == CoordinatorPhase::failed &&
              take->status().error == CoordinatorError::sink,
          "cleanup preserves the original sink failure and failed phase");
    check(staging->status().phase == StagingPhase::aborted, "staging aborted after ack, not left open");
    check(programme->seals.size() == 1 && host->seals.size() == 1 && guest->seals.size() == 1 &&
              programme->seals[0] == period && host->seals[0] == period && guest->seals[0] == period,
          "still exactly one seal per sink to the common prefix after cleanup");
    check(!adapter.completeAbort().ok && !adapter.requestAbort(StagingAbortReason::overflow),
          "duplicate abort attempts from failed are rejected");
    check(!adapter.pumpOnce().ok && !adapter.drainAndFinish().ok, "no work after failed cleanup");
    check(staging->tryEnqueue(ticket, framesOf({&second[0], &second[1], &second[2]}), period, 2 * period, unmuted) ==
              StagingError::wrong_state,
          "producer writes nothing after the staging abort");
    check(programme->seals.size() == 1 && host->seals.size() == 1 && guest->seals.size() == 1,
          "no second seal from duplicate attempts");
}


// One explicitly asserted shared synthetic clock domain for the
// assembler cases. The chunks below all claim it; the assembler
// only compares the id/trusted flag and cannot verify a real clock.
const ClockDomain kAssemblerDomain{42, true};

// Real Mixer -> SameClockStemAssembler -> StagingWriterAdapter ->
// coordinator -> three in-memory sinks. The three rendered blocks
// are fed in different chunk orders; an incomplete interval and
// wrong/untrusted-domain chunks must never submit, a per-chunk
// Guest/Host mute must zero-fill only that track at full length,
// and assembler->stop() must give the real producer ack that
// drainAndFinish() relies on.
void threeTrackAssemblerOutOfOrderBitExactMutedFinish() {
    auto render = std::make_unique<ThreeOutputRender>();
    const Rendered3 pre = render->tick(0);
    check(peakOf(pre.programme) == 0 && peakOf(pre.host) == 0 && peakOf(pre.guest) == 0,
          "assembler case silent FIFO pre-roll");
    for (std::uint64_t n = 1; n <= 4; ++n) (void)render->tick(n * period);
    (void)render->readMeters();

    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(8, 3, 8, period);
    const TakeTicket ticket =
        runningThreeTake(*take, *staging, *programme, *host, *guest, "native-mixer-assembler-3", 1);
    StagingWriterAdapter adapter(*staging, *take);
    check(adapter.bind(ticket), "assembler-case writer binds the authorized take");
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take, 8, period);
    check(assembler->bind(ticket.generation, ticket, kAssemblerDomain, programmeHostGuest()),
          "assembler binds the running coordinator plan, not a caller roster alone");

    std::vector<std::vector<std::uint8_t>> wantP, wantH, wantG;
    const auto collect = [&](const Rendered3& r) {
        check(peakOf(r.programme) <= 0.89125094f + 1e-6f && peakOf(r.host) <= 0.89125094f + 1e-6f &&
                  peakOf(r.guest) <= 0.89125094f + 1e-6f,
              "assembler-case post-limiter block never exceeds the ceiling");
        const auto pBytes = serialize(r.programme), hBytes = serialize(r.host), gBytes = serialize(r.guest);
        check(pBytes != hBytes && pBytes != gBytes && hBytes != gBytes &&
                  !allZero(pBytes) && !allZero(hBytes) && !allZero(gBytes),
              "assembler-case rendered blocks are three distinct non-zero signals");
        wantP.push_back(pBytes);
        wantH.push_back(hBytes);
        wantG.push_back(gBytes);
        return std::array<std::vector<std::uint8_t>, 3>{pBytes, hBytes, gBytes};
    };

    // Block 0: Guest, Programme, Host -- with wrong-domain,
    // untrusted-domain and duplicate attempts that must not mutate
    // the pending interval or submit anything.
    const std::array<std::vector<std::uint8_t>, 3> b0 = collect(render->tick(5 * period));
    const std::uint32_t f0 = 0;
    const auto guestFirst = assembler->accept(ticket, kAssemblerDomain, TrackKind::Guest, b0[2], f0, period);
    check(guestFirst.ok && !guestFirst.committed, "assembler block 0: Guest first, incomplete");
    check(assembler->status().presentTracks == 1 && staging->status().pending == 0 &&
              staging->status().enqueued == 0,
          "assembler block 0: one chunk enqueues nothing");
    const auto wrongDomain = assembler->accept(ticket, ClockDomain{43, true}, TrackKind::Host, b0[1], f0, period);
    check(!wrongDomain.ok && wrongDomain.error == AssemblerError::wrong_clock_domain && !wrongDomain.committed,
          "assembler block 0: wrong clock domain rejected");
    const auto untrusted = assembler->accept(ticket, ClockDomain{42, false}, TrackKind::Host, b0[1], f0, period);
    check(!untrusted.ok && untrusted.error == AssemblerError::untrusted_clock_domain && !untrusted.committed,
          "assembler block 0: untrusted domain rejected");
    const auto duplicate = assembler->accept(ticket, kAssemblerDomain, TrackKind::Guest, b0[2], f0, period);
    check(!duplicate.ok && duplicate.error == AssemblerError::duplicate_track && !duplicate.committed,
          "assembler block 0: duplicate chunk rejected");
    check(assembler->status().presentTracks == 1 && staging->status().pending == 0 &&
              staging->status().enqueued == 0,
          "assembler block 0: rejections stored and submitted nothing");
    const auto programmeSecond = assembler->accept(ticket, kAssemblerDomain, TrackKind::Programme, b0[0], f0, period);
    check(programmeSecond.ok && !programmeSecond.committed && staging->status().pending == 0,
          "assembler block 0: two of three chunks still enqueue nothing");
    const auto hostLast = assembler->accept(ticket, kAssemblerDomain, TrackKind::Host, b0[1], f0, period);
    check(hostLast.ok && hostLast.committed && staging->status().pending == 1 &&
              staging->status().enqueued == 1 && assembler->status().expectedFirstFrame == period,
          "assembler block 0: completing chunk commits exactly once");
    const WriterResult pumped0 = adapter.pumpOnce();
    check(pumped0.ok && pumped0.hadBlock, "assembler block 0 pumped");

    // Block 1: Host (muted), Guest, Programme.
    const std::array<std::vector<std::uint8_t>, 3> b1 = collect(render->tick(6 * period));
    const std::uint32_t f1 = period;
    check(assembler->accept(ticket, kAssemblerDomain, TrackKind::Host, b1[1], f1, period, true).ok &&
              !assembler->accept(ticket, kAssemblerDomain, TrackKind::Guest, b1[2], f1, period).committed,
          "assembler block 1: Host muted first, Guest second, still incomplete");
    check(staging->status().pending == 0 && staging->status().enqueued == 1,
          "assembler block 1: incomplete interval submits nothing");
    check(assembler->accept(ticket, kAssemblerDomain, TrackKind::Programme, b1[0], f1, period).committed,
          "assembler block 1 commits on the last chunk");
    const WriterResult pumped1 = adapter.pumpOnce();
    check(pumped1.ok && pumped1.hadBlock, "assembler block 1 pumped");

    // Block 2: Programme, Guest, Host.
    const std::array<std::vector<std::uint8_t>, 3> b2 = collect(render->tick(7 * period));
    const std::uint32_t f2 = 2 * period;
    check(assembler->accept(ticket, kAssemblerDomain, TrackKind::Programme, b2[0], f2, period).ok &&
              assembler->accept(ticket, kAssemblerDomain, TrackKind::Guest, b2[2], f2, period).ok,
          "assembler block 2: Programme then Guest");
    check(assembler->accept(ticket, kAssemblerDomain, TrackKind::Host, b2[1], f2, period).committed,
          "assembler block 2 commits on the last chunk");
    check(adapter.pumpOnce().ok, "assembler block 2 pumped");

    // The producer ack is the assembler's own stop(), not a manual
    // staging call: drainAndFinish() must succeed only after it.
    const auto stopped = assembler->stop();
    check(stopped.ok && !stopped.committed && assembler->status().phase == AssemblerPhase::stopped,
          "assembler stop reports the real producer ack");
    // All blocks were already pumped, so the empty ring closes at
    // once on the ack; with a pending block it would stay draining.
    check((staging->status().phase == StagingPhase::draining ||
           staging->status().phase == StagingPhase::closed) &&
              staging->status().producerQuiesced,
          "assembler stop quiesced the producer via stopDrain");
    check(adapter.drainAndFinish().ok, "assembler-case drain and finish after the real producer ack");
    check(adapter.phase() == WriterPhase::finished && take->status().phase == CoordinatorPhase::complete &&
              staging->status().phase == StagingPhase::closed &&
              take->status().committedFrames == 3 * period && staging->status().enqueued == 3,
          "assembler case completes exactly the three committed blocks");

    check(programme->appends.size() == 3 && host->appends.size() == 3 && guest->appends.size() == 3,
          "assembler case: all three sinks saw all three blocks");
    for (std::size_t b = 0; b < 3; ++b) {
        const std::uint32_t frame = static_cast<std::uint32_t>(b * period);
        check(programme->appends[b].firstFrame == frame && host->appends[b].firstFrame == frame &&
                  guest->appends[b].firstFrame == frame,
              "assembler case: all tracks share the identical frame prefix per block");
        check(programme->appends[b].bytes == wantP[b] && guest->appends[b].bytes == wantG[b],
              "assembler case: Programme and Guest receive their rendered bytes bit-exactly");
        if (b == 1) {
            check(host->appends[b].bytes.size() == wantH[b].size() && allZero(host->appends[b].bytes),
                  "assembler case: independently muted Host is same-length zero");
        } else {
            check(host->appends[b].bytes == wantH[b], "assembler case: Host receives its bytes bit-exactly");
        }
    }
    check(programme->seals.size() == 1 && programme->seals[0] == 3 * period &&
              host->seals.size() == 1 && host->seals[0] == 3 * period &&
              guest->seals.size() == 1 && guest->seals[0] == 3 * period,
          "assembler case: every sink sealed exactly once to the common 3-block prefix");
    check(!allZero(wantH[2]) && host->appends[2].bytes == wantH[2],
          "assembler case: Host mute does not leak into the following block");
}

// Two complete assembler intervals, then a partial third interval
// and assembler->stop(): only the completed intervals are real,
// the partial chunk is discarded, and the common prefix sealed by
// the writer is exactly the two completed blocks.
void threeTrackAssemblerPartialStopSealsCompletedPrefixOnly() {
    auto render = std::make_unique<ThreeOutputRender>();
    for (std::uint64_t n = 0; n < 5; ++n) (void)render->tick(n * period);
    (void)render->readMeters();

    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(8, 3, 8, period);
    const TakeTicket ticket = runningThreeTake(*take, *staging, *programme, *host, *guest,
                                               "native-mixer-assembler-partial", 1);
    StagingWriterAdapter adapter(*staging, *take);
    check(adapter.bind(ticket), "partial-stop writer binds");
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take, 8, period);
    check(assembler->bind(ticket.generation, ticket, kAssemblerDomain, programmeHostGuest()),
          "partial-stop assembler binds");

    const Rendered3 r0 = render->tick(5 * period);
    const auto p0 = serialize(r0.programme), h0 = serialize(r0.host), g0 = serialize(r0.guest);
    check(assembler->accept(ticket, kAssemblerDomain, TrackKind::Host, h0, 0, period).ok &&
              assembler->accept(ticket, kAssemblerDomain, TrackKind::Guest, g0, 0, period).ok &&
              assembler->accept(ticket, kAssemblerDomain, TrackKind::Programme, p0, 0, period).committed,
          "partial-stop block 0 completes via the assembler");
    const WriterResult pumped0 = adapter.pumpOnce();
    check(pumped0.ok && pumped0.hadBlock, "partial-stop block 0 pumped");

    const Rendered3 r1 = render->tick(6 * period);
    const auto p1 = serialize(r1.programme), h1 = serialize(r1.host), g1 = serialize(r1.guest);
    check(assembler->accept(ticket, kAssemblerDomain, TrackKind::Programme, p1, period, period).ok &&
              assembler->accept(ticket, kAssemblerDomain, TrackKind::Host, h1, period, period).ok &&
              assembler->accept(ticket, kAssemblerDomain, TrackKind::Guest, g1, period, period).committed,
          "partial-stop block 1 completes via the assembler (left unpumped)");
    check(staging->status().pending == 1 && staging->status().enqueued == 2,
          "partial-stop: one complete block still staged, two enqueued");

    // Partial third interval: only Programme arrives. It must never
    // be zero-filled or submitted, whatever stop() does next.
    const Rendered3 r2 = render->tick(7 * period);
    const auto p2 = serialize(r2.programme);
    check(!allZero(p2), "partial-stop partial chunk is real data, not silence");
    const auto partial = assembler->accept(ticket, kAssemblerDomain, TrackKind::Programme, p2,
                                           2 * period, period);
    check(partial.ok && !partial.committed && assembler->status().presentTracks == 1,
          "partial-stop: partial third interval is pending only");
    check(staging->status().pending == 1 && staging->status().enqueued == 2,
          "partial-stop: partial interval enqueued nothing");

    const auto stopped = assembler->stop();
    check(stopped.ok && assembler->status().phase == AssemblerPhase::stopped,
          "partial-stop: assembler stop gives the real producer ack");
    check(staging->status().phase == StagingPhase::draining && staging->status().producerQuiesced &&
              staging->status().pending == 1,
          "partial-stop: only the complete block remains staged after stop");
    check(!assembler->accept(ticket, kAssemblerDomain, TrackKind::Host, serialize(r2.host),
                             2 * period, period).ok,
          "partial-stop: no chunk is accepted after stop");
    check(!assembler->stop().ok, "partial-stop: second stop fails explicitly");

    check(adapter.drainAndFinish().ok, "partial-stop: writer drains the complete block and finishes");
    check(adapter.phase() == WriterPhase::finished && take->status().phase == CoordinatorPhase::complete &&
              staging->status().phase == StagingPhase::closed &&
              take->status().committedFrames == 2 * period,
          "partial-stop: take completes to exactly the two completed blocks");
    check(programme->appends.size() == 2 && host->appends.size() == 2 && guest->appends.size() == 2,
          "partial-stop: sinks received exactly the two complete blocks");
    check(programme->appends[0].bytes == p0 && programme->appends[0].firstFrame == 0 &&
              host->appends[0].bytes == h0 && guest->appends[0].bytes == g0 &&
              programme->appends[1].bytes == p1 && programme->appends[1].firstFrame == period &&
              host->appends[1].bytes == h1 && guest->appends[1].bytes == g1,
          "partial-stop: completed blocks arrive bit-exactly on their own kinds");
    check(programme->seals.size() == 1 && programme->seals[0] == 2 * period &&
              host->seals.size() == 1 && host->seals[0] == 2 * period &&
              guest->seals.size() == 1 && guest->seals[0] == 2 * period,
          "partial-stop: every sink sealed exactly once to the 2-block common prefix");
    check(staging->status().enqueued == 2, "partial-stop: partial interval was never enqueued");
}

// Real three-output Mixer post-limiter blocks through the new
// capture seam producer (whole-batch validation -> strict
// little-endian pack -> existing SameClockStemAssembler) into
// staging/writer/coordinator and in-memory mock sinks. A non-finite
// source copy is rejected before the good block for the same interval
// is committed, so both sides of that rejection are checked. The
// producer path is synchronous and allocation-free per block; this
// claims no non-blocking, hard-realtime or scheduling bound.
void threeTrackCaptureSeamProducerMixerEndToEnd() {
    auto render = std::make_unique<ThreeOutputRender>();
    const Rendered3 pre = render->tick(0);
    check(peakOf(pre.programme) == 0 && peakOf(pre.host) == 0 && peakOf(pre.guest) == 0,
          "capture-seam-mixer: silent FIFO pre-roll");
    for (std::uint64_t n = 1; n <= 4; ++n) (void)render->tick(n * period);
    (void)render->readMeters();

    auto programme = std::make_unique<MemorySink>();
    auto host = std::make_unique<MemorySink>();
    auto guest = std::make_unique<MemorySink>();
    auto take = std::make_unique<MultiTrackTakeCoordinator>(8);
    auto staging = std::make_unique<MultiTrackStaging>(8, 3, 8, period);
    const TakeTicket ticket =
        runningThreeTake(*take, *staging, *programme, *host, *guest,
                         "native-mixer-capture-seam-3", 1);
    StagingWriterAdapter adapter(*staging, *take);
    check(adapter.bind(ticket), "capture-seam-mixer: writer binds the authorized take");
    auto assembler = std::make_unique<SameClockStemAssembler>(*staging, *take, 8, period);
    auto producer = std::make_unique<fw::test::SameClockSyntheticBlockProducer>(*assembler);
    const auto roster = programmeHostGuest();
    check(producer->bind(ticket.generation, ticket, kAssemblerDomain, roster),
          "capture-seam-mixer: producer binds the exact running roster/ticket/domain");

    std::vector<std::vector<std::uint8_t>> wantP, wantH, wantG;
    const auto collect = [&](const Rendered3& r) {
        check(peakOf(r.programme) <= 0.89125094f + 1e-6f &&
                  peakOf(r.host) <= 0.89125094f + 1e-6f &&
                  peakOf(r.guest) <= 0.89125094f + 1e-6f,
              "capture-seam-mixer: post-limiter block never exceeds the ceiling");
        const auto pBytes = serialize(r.programme);
        const auto hBytes = serialize(r.host);
        const auto gBytes = serialize(r.guest);
        check(pBytes != hBytes && pBytes != gBytes && hBytes != gBytes &&
                  !allZero(pBytes) && !allZero(hBytes) && !allZero(gBytes),
              "capture-seam-mixer: three post-limiter signals remain distinct and non-silent");
        wantP.push_back(pBytes);
        wantH.push_back(hBytes);
        wantG.push_back(gBytes);
        return std::array<std::vector<std::uint8_t>, 3>{pBytes, hBytes, gBytes};
    };
    const auto batchOf = [](const Rendered3& r) {
        return std::array<fw::test::CaptureTrackBlock, 3>{{
            fw::test::CaptureTrackBlock{TrackKind::Programme, r.programme},
            fw::test::CaptureTrackBlock{TrackKind::Host, r.host},
            fw::test::CaptureTrackBlock{TrackKind::Guest, r.guest}}};
    };

    // Block 0: unmuted straight through.
    const Rendered3 r0 = render->tick(5 * period);
    (void)collect(r0);
    const std::array<bool, 3> unmuted{{false, false, false}};
    const auto batch0 = batchOf(r0);
    const auto pushed0 = producer->pushBlock(ticket, kAssemblerDomain, batch0, 0, period, unmuted);
    check(pushed0.ok && pushed0.committed, "capture-seam-mixer: block 0 commits via capture seam");
    check(staging->status().pending == 1 && staging->status().enqueued == 1 &&
              programme->appends.empty() && host->appends.empty() && guest->appends.empty(),
          "capture-seam-mixer: block 0 stages only, no direct sink write");
    const WriterResult pumped0 = adapter.pumpOnce();
    check(pumped0.ok && pumped0.hadBlock &&
              programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1,
          "capture-seam-mixer: block 0 pumps to all three mock sinks");
    check(programme->appends[0].bytes == wantP[0] &&
              host->appends[0].bytes == wantH[0] && guest->appends[0].bytes == wantG[0] &&
              programme->appends[0].firstFrame == 0 && host->appends[0].firstFrame == 0 &&
              guest->appends[0].firstFrame == 0,
          "capture-seam-mixer: block 0 reaches every sink bit-exact at frame 0");

    // Block 1: a non-finite copy of Guest is rejected before anything is
    // stored; the good Guest-muted block then commits for the same interval.
    const Rendered3 r1 = render->tick(6 * period);
    (void)collect(r1);
    Rendered3 bad = r1;
    bad.guest[5].r = std::numeric_limits<float>::quiet_NaN();
    const auto badBatch = batchOf(bad);
    const std::array<bool, 3> guestMuted{{false, false, true}};
    const auto badPush =
        producer->pushBlock(ticket, kAssemblerDomain, badBatch, period, period, guestMuted);
    check(!badPush.ok && !badPush.committed &&
              badPush.error == fw::test::CaptureBlockError::non_finite &&
              badPush.trackIndex == 2 && badPush.frameIndex == 5 && badPush.channelIndex == 1,
          "capture-seam-mixer: non-finite Guest source is rejected with exact location");
    check(assembler->status().presentTracks == 0 &&
              assembler->status().expectedFirstFrame == period &&
              producer->expectedFirstFrame() == period &&
              staging->status().pending == 0 && staging->status().enqueued == 1 &&
              staging->status().nextFrame == period &&
              programme->appends.size() == 1 && host->appends.size() == 1 &&
              guest->appends.size() == 1,
          "capture-seam-mixer: rejected bad source leaves assembler/staging/sinks untouched");
    const auto batch1 = batchOf(r1);
    const auto pushed1 =
        producer->pushBlock(ticket, kAssemblerDomain, batch1, period, period, guestMuted);
    check(pushed1.ok && pushed1.committed && staging->status().pending == 1 &&
              staging->status().enqueued == 2 &&
              producer->expectedFirstFrame() == 2 * period,
          "capture-seam-mixer: good Guest-muted block commits for the same interval");
    const WriterResult pumped1 = adapter.pumpOnce();
    check(pumped1.ok && pumped1.hadBlock, "capture-seam-mixer: block 1 pumps");
    check(programme->appends.size() == 2 && host->appends.size() == 2 &&
              guest->appends.size() == 2 && programme->appends[1].firstFrame == period &&
              host->appends[1].firstFrame == period && guest->appends[1].firstFrame == period &&
              programme->appends[1].bytes == wantP[1] && host->appends[1].bytes == wantH[1],
          "capture-seam-mixer: block 1 Programme/Host are verbatim at the shared frame");
    check(guest->appends[1].bytes.size() == wantG[1].size() &&
              allZero(guest->appends[1].bytes),
          "capture-seam-mixer: muted Guest is zero-filled at identical length");

    // Block 2: unmuted again, proving the same-block mute did not leak.
    const Rendered3 r2 = render->tick(7 * period);
    (void)collect(r2);
    const auto batch2 = batchOf(r2);
    const auto pushed2 =
        producer->pushBlock(ticket, kAssemblerDomain, batch2, 2 * period, period, unmuted);
    check(pushed2.ok && pushed2.committed && adapter.pumpOnce().ok,
          "capture-seam-mixer: block 2 commits and pumps after rejected source");
    check(programme->appends.size() == 3 && host->appends.size() == 3 &&
              guest->appends.size() == 3 && programme->appends[2].bytes == wantP[2] &&
              host->appends[2].bytes == wantH[2] && guest->appends[2].bytes == wantG[2] &&
              !allZero(guest->appends[2].bytes),
          "capture-seam-mixer: block 2 restores all three bit-exact unmuted tracks");

    const auto stopped = producer->stop();
    check(stopped.ok && producer->phase() == fw::test::CaptureProducerPhase::stopped,
          "capture-seam-mixer: producer stop forwards the real ack");
    check(adapter.drainAndFinish().ok && adapter.phase() == WriterPhase::finished &&
              take->status().phase == CoordinatorPhase::complete &&
              take->status().committedFrames == 3 * period &&
              staging->status().phase == StagingPhase::closed &&
              staging->status().enqueued == 3,
          "capture-seam-mixer: complete take seals the common three-block prefix");
    check(programme->seals.size() == 1 && host->seals.size() == 1 && guest->seals.size() == 1 &&
              programme->seals[0] == 3 * period && host->seals[0] == 3 * period &&
              guest->seals[0] == 3 * period,
          "capture-seam-mixer: every sink sealed exactly once to 1440 frames");
}

} // namespace

int main() {
    try {
        happyPathPostLimiterVerbatimMutedBlockAndFinish();
        staleTicketAndStopIsolateGenerations();
        threeTrackHappyPathGuestIndependentSameFrame();
        threeTrackSecondBlockFailureSealsCommonPrefix(TrackKind::Host, "native-mixer-3-host-fail");
        threeTrackSecondBlockFailureSealsCommonPrefix(TrackKind::Guest, "native-mixer-3-guest-fail");
        threeTrackAssemblerOutOfOrderBitExactMutedFinish();
        threeTrackAssemblerPartialStopSealsCompletedPrefixOnly();
        threeTrackCaptureSeamProducerMixerEndToEnd();
    } catch (const std::exception& e) {
        std::cerr << "Failed: " << e.what() << '\n';
        return 1;
    }
    std::cout << "Multitrack native mixer passed: real Mixer post-limiter blocks through staging/writer/coordinator, "
                 "muted zero-fill, stale-ticket and stop isolation, three-track Guest independence and "
                 "second/third-sink second-block failure sealing to the common prefix, plus the "
                 "capture seam producer and SameClockStemAssembler end-to-end cases (varying chunk order, wrong-domain and "
                 "incomplete intervals never submit, independent mute, partial-stop common prefix, "
                 "real producer ack) under one synthetic shared clock.\n";
    return 0;
}
