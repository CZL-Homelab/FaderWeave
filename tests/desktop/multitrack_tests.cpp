// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/multitrack.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <vector>

// Synthetic one-shot allocation failure injection for the muted
// zero-fill path; no production hook is added.
namespace {
struct AllocationFailure {
    std::size_t bytes = 0;
    int remaining = 0;
};
AllocationFailure g_allocationFailure;
} // namespace

void* operator new(std::size_t size) {
    if (g_allocationFailure.remaining > 0 && size == g_allocationFailure.bytes) {
        --g_allocationFailure.remaining;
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

class ThrowOnAllocation {
public:
    explicit ThrowOnAllocation(std::size_t bytes) {
        g_allocationFailure = AllocationFailure{bytes, 1};
    }
    ~ThrowOnAllocation() { g_allocationFailure = AllocationFailure{}; }
    ThrowOnAllocation(const ThrowOnAllocation&) = delete;
    ThrowOnAllocation& operator=(const ThrowOnAllocation&) = delete;
};

class FixedSink final : public fw::MultiTrackSink {
public:
    std::array<std::uint32_t, 4> seals{};
    std::size_t sealCalls = 0;
    std::size_t appendCalls = 0;

    bool append(std::span<const std::uint8_t>, std::uint32_t) noexcept override {
        ++appendCalls;
        return true;
    }
    bool seal(std::uint32_t committed) noexcept override {
        if (sealCalls < seals.size()) seals[sealCalls] = committed;
        ++sealCalls;
        return true;
    }
};

using namespace fw;

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Failed: " << message << '\n';
        std::exit(1);
    }
}

struct AppendRecord {
    std::vector<std::uint8_t> bytes;
    std::uint32_t firstFrame = 0;
};

// In-memory sink only: records every append attempt (bytes copy and
// firstFrame) and every seal() call with the committed prefix it was
// asked for. A configured failOnCall makes that 1-based append
// invocation return false; failSeal makes every seal() return false.
class RecordingSink final : public MultiTrackSink {
public:
    std::vector<AppendRecord> appends;
    std::vector<std::uint32_t> seals;
    std::size_t failOnCall = 0; // 0 means never fail.
    bool failSeal = false;
    std::size_t calls = 0;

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

std::vector<std::uint8_t> batch(std::uint32_t count, std::size_t bytesPerFrame, std::uint8_t fill) {
    return std::vector<std::uint8_t>(static_cast<std::size_t>(count) * bytesPerFrame, fill);
}

bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t byte) { return byte == 0; });
}

std::vector<MultiTrackFrame> framesOf(std::initializer_list<const std::vector<std::uint8_t>*> payloads) {
    std::vector<MultiTrackFrame> frames;
    for (const auto* payload : payloads) frames.push_back(MultiTrackFrame{*payload});
    return frames;
}

void distinctPayloadsThreeTracks() {
    check(kMaxMultiTracks == 3, "kMaxMultiTracks is 3");
    check(kMultiTrackCapacityFrames == 65536, "kMultiTrackCapacityFrames is 65536");

    RecordingSink programme, host, guest;
    MultiTrack tracks(2);
    check(tracks.addTrack("programme", &programme), "add programme track");
    check(tracks.addTrack("host", &host), "add host track");
    check(tracks.addTrack("guest", &guest), "add guest track");
    check(tracks.begin(), "begin 3-track run");

    // Each track carries its own payload for the same frame range.
    const auto p1 = batch(4, 2, 0x10);
    const auto h1 = batch(4, 2, 0x20);
    const auto g1 = batch(4, 2, 0x30);
    check(tracks.push(framesOf({&p1, &h1, &g1}), 4, 0), "push first batch");
    const auto p2 = batch(4, 2, 0x11);
    const auto h2 = batch(4, 2, 0x21);
    const auto g2 = batch(4, 2, 0x31);
    check(tracks.push(framesOf({&p2, &h2, &g2}), 4, 4), "push second batch");

    check(programme.appends.size() == 2 && host.appends.size() == 2 && guest.appends.size() == 2,
          "all sinks saw two batches");
    check(programme.appends[0].bytes == p1 && programme.appends[1].bytes == p2,
          "programme saw only its own payloads");
    check(host.appends[0].bytes == h1 && host.appends[1].bytes == h2, "host saw only its own payloads");
    check(guest.appends[0].bytes == g1 && guest.appends[1].bytes == g2, "guest saw only its own payloads");
    for (const RecordingSink* sink : {&programme, &host, &guest}) {
        check(sink->appends[0].firstFrame == 0 && sink->appends[1].firstFrame == 4,
              "sinks share firstFrames 0, 4");
        check(sink->seals.empty(), "sinks not sealed before finish");
    }
    const MultiTrackStatus running = tracks.status();
    check(running.phase == MultiTrackPhase::running, "run still running");
    check(running.accepted == 8, "accepted is 8");
    check(running.tracks == 3, "status reports 3 tracks");
    check(running.written[0] == 8 && running.written[1] == 8 && running.written[2] == 8,
          "written is 8 for all tracks");

    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete, "finish completes");
    check(done.accepted == 8 && done.committed == 8, "committed equals accepted at completion");
    check(done.recovered, "completion reports recovered");
    check(done.written[0] == 8 && done.written[1] == 8 && done.written[2] == 8,
          "written == accepted == 8 for all tracks");
    for (const RecordingSink* sink : {&programme, &host, &guest})
        check(sink->seals.size() == 1 && sink->seals[0] == 8, "each sink sealed exactly once to 8");
    tracks.finish();
    check(programme.seals.size() == 1 && host.seals.size() == 1 && guest.seals.size() == 1,
          "second finish does not reseal");
}

void mutedTrackIsolated() {
    RecordingSink first, second, third;
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "muted: add first track");
    check(tracks.addTrack("second", &second), "muted: add second track");
    check(tracks.addTrack("third", &third), "muted: add third track");
    check(tracks.begin(), "muted: begin");
    tracks.setMuted(1, true);

    const auto a = batch(4, 2, 0xab);
    const auto b = batch(4, 2, 0xcd);
    const auto c = batch(4, 2, 0xef);
    check(tracks.push(framesOf({&a, &b, &c}), 4, 0), "muted: push first batch");
    check(first.appends.size() == 1 && first.appends[0].bytes == a && first.appends[0].firstFrame == 0,
          "muted: unmuted first track saw its real bytes");
    check(third.appends.size() == 1 && third.appends[0].bytes == c && third.appends[0].firstFrame == 0,
          "muted: unmuted third track saw its real bytes");
    check(second.appends.size() == 1 && second.appends[0].firstFrame == 0,
          "muted: muted track saw the same frame range");
    check(second.appends[0].bytes.size() == b.size(), "muted: muted batch has identical length");
    check(allZero(second.appends[0].bytes), "muted: muted batch bytes are all zero");

    tracks.setMuted(1, false);
    const auto a2 = batch(2, 2, 0x01);
    const auto b2 = batch(2, 2, 0x02);
    const auto c2 = batch(2, 2, 0x03);
    check(tracks.push(framesOf({&a2, &b2, &c2}), 2, 4), "muted: push after unmute");
    check(second.appends[1].bytes == b2, "muted: unmuted track resumes its real payload");

    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::complete, "muted: run completes");
}

void registrationRejections() {
    RecordingSink a, b, c, d;
    MultiTrack tracks(2);
    check(tracks.addTrack("a", &a), "reject: add a");
    check(!tracks.addTrack("a", &b), "reject: duplicate id refused");
    check(tracks.status().reason == MultiTrackError::duplicate_track, "reject: duplicate id recorded");
    check(!tracks.addTrack("b", &a), "reject: duplicate sink object refused");
    check(tracks.status().reason == MultiTrackError::duplicate_sink, "reject: duplicate sink recorded");
    check(!tracks.addTrack("empty-id-ok", nullptr), "reject: null sink refused");
    check(tracks.addTrack("b", &b), "reject: add b");
    check(tracks.addTrack("c", &c), "reject: add c");
    check(!tracks.addTrack("d", &d), "reject: fourth track refused");
    check(tracks.begin(), "reject: begin succeeds after rejected registrations");
    check(tracks.status().reason == MultiTrackError::none, "begin clears stale rejection reason");
    check(!tracks.addTrack("late", &d), "reject: addTrack after begin refused");

    MultiTrack noTracks(2);
    check(!noTracks.begin(), "reject: begin without tracks refused");
    MultiTrack badZero(0);
    RecordingSink x;
    check(badZero.addTrack("x", &x), "reject: register for bad bytesPerFrame");
    check(!badZero.begin(), "reject: bytesPerFrame 0 refused");
    MultiTrack badBig(kMaxBytesPerFrame + 1);
    check(badBig.addTrack("x", &x), "reject: register for oversized bytesPerFrame");
    check(!badBig.begin(), "reject: bytesPerFrame above max refused");
}

void malformedPushesDoNotFailRun() {
    RecordingSink a, b;
    MultiTrack tracks(2);
    check(tracks.addTrack("a", &a), "malformed: add a");
    check(tracks.addTrack("b", &b), "malformed: add b");
    const auto x = batch(4, 2, 0x10);
    const auto y = batch(4, 2, 0x20);
    check(!tracks.push(framesOf({&x, &y}), 4, 0), "malformed: push before begin refused");
    check(tracks.begin(), "malformed: begin");
    check(!tracks.push(framesOf({&x, &y}), 4, 4), "malformed: out-of-order firstFrame refused");
    check(tracks.push(framesOf({&x, &y}), 4, 0), "malformed: firstFrame 0 is in order");
    check(tracks.status().accepted == 4, "malformed: accepted advanced only by the good push");
    check(tracks.push(framesOf({&x, &y}), 4, 4), "malformed: sequential push accepted");
    check(!tracks.push(framesOf({&x}), 2, 8), "malformed: wrong frame count refused");
    check(!tracks.push(framesOf({&x, &y}), 0, 8), "malformed: zero count refused");
    const auto shortPayload = batch(2, 2, 0x10);
    check(!tracks.push(framesOf({&shortPayload, &y}), 4, 8), "malformed: short payload refused");
    check(tracks.status().phase == MultiTrackPhase::running, "malformed: run still running");
    check(tracks.status().accepted == 8, "malformed: accepted unchanged by bad pushes");
    check(a.appends.size() == 2 && b.appends.size() == 2, "malformed: bad pushes wrote nothing");
    tracks.cancel();
    check(tracks.status().phase == MultiTrackPhase::cancelled, "malformed: cancel after bad pushes");
}

void capacityFailureSealsCommonPrefix() {
    RecordingSink a, b;
    MultiTrack tracks(1);
    check(tracks.addTrack("a", &a), "capacity: add a");
    check(tracks.addTrack("b", &b), "capacity: add b");
    check(tracks.begin(), "capacity: begin");
    const auto full = batch(kMultiTrackCapacityFrames, 1, 0x55);
    check(tracks.push(framesOf({&full, &full}), kMultiTrackCapacityFrames, 0), "capacity: fill exactly");
    const auto one = batch(1, 1, 0x56);
    check(!tracks.push(framesOf({&one, &one}), 1, kMultiTrackCapacityFrames), "capacity: overflow refused");
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "capacity: overflow fails the run");
    check(failed.reason == MultiTrackError::capacity, "capacity: reason is capacity");
    check(failed.accepted == kMultiTrackCapacityFrames, "capacity: accepted stays at the cap");
    check(failed.committed == kMultiTrackCapacityFrames && failed.recovered,
          "capacity: sinks sealed to the common prefix");
    check(a.seals.size() == 1 && b.seals.size() == 1, "capacity: both sinks sealed once");
    check(!tracks.push(framesOf({&one, &one}), 1, kMultiTrackCapacityFrames), "capacity: push after failure refused");
}

void partialSinkFailureNeverReportsComplete() {
    RecordingSink a, b, c;
    b.failOnCall = 2; // Second batch fails on the middle sink only.
    MultiTrack tracks(2);
    check(tracks.addTrack("a", &a), "partial: add a");
    check(tracks.addTrack("b", &b), "partial: add b");
    check(tracks.addTrack("c", &c), "partial: add c");
    check(tracks.begin(), "partial: begin");
    const auto p1 = batch(4, 2, 0x10);
    const auto h1 = batch(4, 2, 0x20);
    const auto g1 = batch(4, 2, 0x30);
    check(tracks.push(framesOf({&p1, &h1, &g1}), 4, 0), "partial: first batch accepted");
    const auto p2 = batch(4, 2, 0x11);
    const auto h2 = batch(4, 2, 0x21);
    const auto g2 = batch(4, 2, 0x31);
    check(!tracks.push(framesOf({&p2, &h2, &g2}), 4, 4), "partial: failing batch refused");
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "partial: failure fails the run");
    check(failed.reason == MultiTrackError::sink, "partial: reason is sink");
    check(failed.accepted == 4, "partial: accepted stays at the last common batch");
    check(failed.written[0] == 8, "partial: first sink had already written the failing batch");
    check(failed.written[1] == 4, "partial: failing sink kept only the accepted batch");
    check(failed.committed == 4 && failed.recovered, "partial: all sinks sealed to the common prefix 4");
    for (const RecordingSink* sink : {&a, &b, &c})
        check(sink->seals.size() == 1 && sink->seals[0] == 4, "partial: each sink sealed once to 4");
    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::failed, "partial: finish after failure stays failed");
}

void failedSealForbidsComplete() {
    RecordingSink a, b;
    b.failSeal = true;
    MultiTrack tracks(2);
    check(tracks.addTrack("a", &a), "seal: add a");
    check(tracks.addTrack("b", &b), "seal: add b");
    check(tracks.begin(), "seal: begin");
    const auto x = batch(4, 2, 0x10);
    const auto y = batch(4, 2, 0x20);
    check(tracks.push(framesOf({&x, &y}), 4, 0), "seal: push");
    tracks.finish();
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "seal: failed seal forbids complete");
    check(failed.reason == MultiTrackError::sink, "seal: reason is sink");
    check(failed.committed == 4, "seal: committed records the requested prefix");
    check(!failed.recovered, "seal: recovered is false when a seal failed");
    check(a.seals.size() == 1 && b.seals.size() == 1, "seal: every sink was sealed once");
}

void cancelSealsExactlyOnce() {
    RecordingSink a, b;
    MultiTrack tracks(2);
    check(tracks.addTrack("a", &a), "cancel: add a");
    check(tracks.addTrack("b", &b), "cancel: add b");
    check(tracks.begin(), "cancel: begin");
    const auto x = batch(2, 2, 0x10);
    const auto y = batch(2, 2, 0x20);
    check(tracks.push(framesOf({&x, &y}), 2, 0), "cancel: push");
    tracks.cancel();
    const MultiTrackStatus cancelled = tracks.status();
    check(cancelled.phase == MultiTrackPhase::cancelled, "cancel: phase is cancelled");
    check(cancelled.reason == MultiTrackError::interrupted, "cancel: reason is interrupted");
    check(cancelled.committed == 2 && cancelled.recovered, "cancel: sealed to accepted");
    check(a.seals.size() == 1 && b.seals.size() == 1, "cancel: sealed exactly once");
    check(!tracks.push(framesOf({&x, &y}), 2, 2), "cancel: push after cancel refused");
    tracks.cancel();
    check(a.seals.size() == 1 && b.seals.size() == 1, "cancel: second cancel does not reseal");
}

void mutedZeroFillAllocationFailureSealsPrefix() {
    FixedSink first, second;
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "alloc: add first");
    check(tracks.addTrack("second", &second), "alloc: add second");
    check(tracks.begin(), "alloc: begin");
    const auto a1 = batch(4, 2, 0x10);
    const auto b1 = batch(4, 2, 0x20);
    check(tracks.push(framesOf({&a1, &b1}), 4, 0), "alloc: first batch accepted");
    tracks.setMuted(1, true);
    const auto a2 = batch(4, 2, 0x11);
    const auto b2 = batch(4, 2, 0x21);
    const auto failing = framesOf({&a2, &b2});
    bool pushed = true;
    {
        ThrowOnAllocation fault(8); // Muted zero-fill: 4 frames * 2 bytes.
        pushed = tracks.push(failing, 4, 4);
    }
    check(!pushed, "alloc: muted zero-fill allocation failure refused");
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "alloc: allocation failure fails the run");
    check(failed.reason == MultiTrackError::sink, "alloc: reason is sink");
    check(failed.accepted == 4, "alloc: accepted stays at the common prefix");
    check(failed.written[0] == 8 && failed.written[1] == 4,
          "alloc: partial first sink write is visible but not accepted");
    check(failed.committed == 4 && failed.recovered,
          "alloc: every sink sealed once to the common prefix 4");
    check(first.sealCalls == 1 && first.seals[0] == 4 &&
              second.sealCalls == 1 && second.seals[0] == 4,
          "alloc: both sinks sealed once to 4");
    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::failed,
          "alloc: finish after allocation failure stays failed");
}

} // namespace

int main() {
    distinctPayloadsThreeTracks();
    mutedTrackIsolated();
    registrationRejections();
    malformedPushesDoNotFailRun();
    capacityFailureSealsCommonPrefix();
    partialSinkFailureNeverReportsComplete();
    failedSealForbidsComplete();
    cancelSealsExactlyOnce();
    mutedZeroFillAllocationFailureSealsPrefix();
    std::cout << "Multitrack passed (device-free, max 3 tracks)\n";
    return 0;
}
