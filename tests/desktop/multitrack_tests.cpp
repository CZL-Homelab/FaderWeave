// SPDX-License-Identifier: AGPL-3.0-only
#include "multitrack.hpp"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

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
// firstFrame) and every seal call (committed argument). A configured
// failOnCall makes that 1-based append invocation return false, and
// failSeal makes seal() return false.
class RecordingSink final : public MultiTrackSink {
public:
    std::vector<AppendRecord> appends;
    std::vector<std::uint32_t> seals; // Committed argument per seal() call.
    std::size_t failOnCall = 0;       // 0 means never fail an append.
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

// Distinct payload per track: byte for frame f of track i is
// 0x10 * (i + 1) + f, repeated across bytesPerFrame bytes.
std::vector<std::uint8_t> makePayload(std::uint32_t count, std::uint32_t bytesPerFrame,
                                      std::size_t trackIndex, std::uint32_t firstFrame) {
    std::vector<std::uint8_t> payload;
    payload.reserve(static_cast<std::size_t>(count) * bytesPerFrame);
    for (std::uint32_t offset = 0; offset < count; ++offset) {
        const std::uint8_t fill =
            static_cast<std::uint8_t>(0x10 * (trackIndex + 1) + firstFrame + offset);
        payload.insert(payload.end(), bytesPerFrame, fill);
    }
    return payload;
}

std::vector<std::vector<std::uint8_t>> makePayloads(std::size_t trackCount, std::uint32_t count,
                                                    std::uint32_t bytesPerFrame,
                                                    std::uint32_t firstFrame) {
    std::vector<std::vector<std::uint8_t>> payloads;
    for (std::size_t i = 0; i < trackCount; ++i)
        payloads.push_back(makePayload(count, bytesPerFrame, i, firstFrame));
    return payloads;
}

// Frames borrow from payloads; push() immediately, before payloads goes away.
std::vector<MultiTrackFrame> framesFor(const std::vector<std::vector<std::uint8_t>>& payloads) {
    std::vector<MultiTrackFrame> frames;
    frames.reserve(payloads.size());
    for (const auto& payload : payloads) {
        MultiTrackFrame frame;
        frame.bytes = payload;
        frames.push_back(frame);
    }
    return frames;
}

bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t byte) { return byte == 0; });
}

void expectAppends(const RecordingSink& sink, const std::vector<std::vector<std::uint8_t>>& expectedPayloads,
                   const std::vector<std::uint32_t>& expectedFirstFrames, const char* message) {
    check(sink.appends.size() == expectedPayloads.size(), message);
    for (std::size_t i = 0; i < expectedPayloads.size(); ++i) {
        check(sink.appends[i].bytes == expectedPayloads[i], message);
        check(sink.appends[i].firstFrame == expectedFirstFrames[i], message);
    }
}

void threeIndependentTracks() {
    check(kMaxMultiTracks == 3, "kMaxMultiTracks is 3");
    check(kMultiTrackCapacityFrames == 65536, "kMultiTrackCapacityFrames is 65536");
    check(kMaxBytesPerFrame == 8, "kMaxBytesPerFrame is 8");

    RecordingSink first, second, third;
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "threeIndependentTracks: add first track");
    check(tracks.addTrack("second", &second), "threeIndependentTracks: add second track");
    check(tracks.addTrack("third", &third), "threeIndependentTracks: add third track");
    check(tracks.begin(), "threeIndependentTracks: begin");

    const auto batch1 = makePayloads(3, 4, 2, 0);
    check(tracks.push(framesFor(batch1), 4, 0), "threeIndependentTracks: push batch 1");
    const auto batch2 = makePayloads(3, 4, 2, 4);
    check(tracks.push(framesFor(batch2), 4, 4), "threeIndependentTracks: push batch 2");

    // Each sink got exactly its own payloads, with the shared firstFrames.
    expectAppends(first, {batch1[0], batch2[0]}, {0, 4}, "threeIndependentTracks: first sink payloads");
    expectAppends(second, {batch1[1], batch2[1]}, {0, 4}, "threeIndependentTracks: second sink payloads");
    expectAppends(third, {batch1[2], batch2[2]}, {0, 4}, "threeIndependentTracks: third sink payloads");
    check(first.seals.empty() && second.seals.empty() && third.seals.empty(),
          "threeIndependentTracks: no seals before finish");

    const MultiTrackStatus running = tracks.status();
    check(running.phase == MultiTrackPhase::running, "threeIndependentTracks: still running");
    check(running.tracks == 3, "threeIndependentTracks: status reports 3 tracks");
    check(running.accepted == 8, "threeIndependentTracks: accepted is 8");
    check(running.written[0] == 8 && running.written[1] == 8 && running.written[2] == 8,
          "threeIndependentTracks: written is 8 for all tracks");

    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete, "threeIndependentTracks: finish completes");
    check(done.reason == MultiTrackError::none, "threeIndependentTracks: reason is none");
    check(done.recovered, "threeIndependentTracks: recovered is true");
    check(done.accepted == 8 && done.committed == 8, "threeIndependentTracks: accepted == committed == 8");
    check(done.written[0] == 8 && done.written[1] == 8 && done.written[2] == 8,
          "threeIndependentTracks: written is 8 for all tracks");
    check(first.seals == std::vector<std::uint32_t>{8} && second.seals == std::vector<std::uint32_t>{8} &&
              third.seals == std::vector<std::uint32_t>{8},
          "threeIndependentTracks: each sink sealed exactly once with committed 8");
}

void muteOneTrack() {
    RecordingSink first, second, third;
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "muteOneTrack: add first track");
    check(tracks.addTrack("second", &second), "muteOneTrack: add second track");
    check(tracks.addTrack("third", &third), "muteOneTrack: add third track");
    check(tracks.begin(), "muteOneTrack: begin");
    tracks.setMuted(1, true); // Mute track 1 before batch 1.

    const auto batch1 = makePayloads(3, 4, 2, 0);
    check(tracks.push(framesFor(batch1), 4, 0), "muteOneTrack: push batch 1");
    expectAppends(first, {batch1[0]}, {0}, "muteOneTrack: track 0 gets real payloads");
    expectAppends(third, {batch1[2]}, {0}, "muteOneTrack: track 2 gets real payloads");
    check(second.appends.size() == 1, "muteOneTrack: muted track saw one batch");
    check(second.appends[0].firstFrame == 0, "muteOneTrack: muted batch keeps firstFrame");
    check(second.appends[0].bytes.size() == batch1[1].size(), "muteOneTrack: muted batch has identical length");
    check(allZero(second.appends[0].bytes), "muteOneTrack: muted batch bytes are all zero");

    tracks.setMuted(1, false); // Unmute before batch 2.
    const auto batch2 = makePayloads(3, 4, 2, 4);
    check(tracks.push(framesFor(batch2), 4, 4), "muteOneTrack: push batch 2 after unmute");
    expectAppends(second, {std::vector<std::uint8_t>(batch1[1].size(), 0), batch2[1]}, {0, 4},
                  "muteOneTrack: real payloads resume after unmute");
    expectAppends(first, {batch1[0], batch2[0]}, {0, 4}, "muteOneTrack: track 0 second batch");
    expectAppends(third, {batch1[2], batch2[2]}, {0, 4}, "muteOneTrack: track 2 second batch");

    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete, "muteOneTrack: finish completes");
    check(done.accepted == 8 && done.written[0] == 8 && done.written[1] == 8 && done.written[2] == 8,
          "muteOneTrack: muted track still counts written frames");
    check(first.seals.size() == 1 && second.seals.size() == 1 && third.seals.size() == 1,
          "muteOneTrack: sinks sealed exactly once");
}

void rejections() {
    // begin() with no tracks.
    MultiTrack empty(2);
    check(!empty.begin(), "rejections: begin with 0 tracks fails");
    check(empty.status().phase == MultiTrackPhase::idle, "rejections: empty begin leaves phase idle");
    check(empty.status().tracks == 0, "rejections: empty run has 0 tracks");

    // bytesPerFrame outside 1..8 makes begin() fail; 1 and 8 are allowed.
    {
        RecordingSink sink;
        MultiTrack zero(0);
        check(zero.addTrack("only", &sink), "rejections: add track for bytesPerFrame 0");
        check(!zero.begin(), "rejections: begin with bytesPerFrame 0 fails");
        check(zero.status().phase == MultiTrackPhase::idle, "rejections: bytesPerFrame 0 leaves phase idle");
    }
    {
        RecordingSink sink;
        MultiTrack nine(9);
        check(nine.addTrack("only", &sink), "rejections: add track for bytesPerFrame 9");
        check(!nine.begin(), "rejections: begin with bytesPerFrame 9 fails");
        check(nine.status().phase == MultiTrackPhase::idle, "rejections: bytesPerFrame 9 leaves phase idle");
    }
    {
        RecordingSink sink;
        MultiTrack one(1);
        check(one.addTrack("only", &sink) && one.begin(), "rejections: bytesPerFrame 1 begins");
        RecordingSink sink8;
        MultiTrack eight(8);
        check(eight.addTrack("only", &sink8) && eight.begin(), "rejections: bytesPerFrame 8 begins");
    }

    // Registration rejections.
    RecordingSink first, second, third, extra;
    MultiTrack tracks(2);
    check(!tracks.addTrack("first", nullptr), "rejections: null sink fails");
    check(tracks.addTrack("first", &first), "rejections: add first track");
    check(!tracks.addTrack("first", &second), "rejections: duplicate id fails");
    check(!tracks.addTrack("other", &first), "rejections: duplicate sink object fails");
    check(tracks.addTrack("second", &second), "rejections: add second track");
    check(tracks.addTrack("third", &third), "rejections: add third track");
    check(!tracks.addTrack("fourth", &extra), "rejections: 4th track fails");
    check(tracks.status().tracks == 3, "rejections: track count stays 3 after 4th addTrack fails");

    // push before begin.
    const auto sample = makePayloads(3, 4, 2, 0);
    check(!tracks.push(framesFor(sample), 4, 0), "rejections: push before begin fails");
    check(tracks.status().phase == MultiTrackPhase::idle, "rejections: push before begin leaves phase idle");
    check(tracks.status().accepted == 0 && first.appends.empty() && second.appends.empty() &&
              third.appends.empty(),
          "rejections: push before begin changes no state");

    // A successful begin clears the duplicate rejection reason.
    check(tracks.begin(), "rejections: begin");
    check(tracks.status().reason == MultiTrackError::none,
          "rejections: begin clears duplicate rejection reason");

    // frames.size() != registered track count.
    {
        const auto twoPayloads = makePayloads(2, 4, 2, 0);
        check(!tracks.push(framesFor(twoPayloads), 4, 0), "rejections: frames.size() != track count fails");
        check(tracks.status().accepted == 0 && first.appends.empty(),
              "rejections: wrong frames.size() changes no state");
        check(tracks.status().phase == MultiTrackPhase::running,
              "rejections: wrong frames.size() leaves run running");
    }

    // count == 0.
    check(!tracks.push(framesFor(makePayloads(3, 0, 2, 0)), 0, 0), "rejections: count == 0 fails");
    check(tracks.status().accepted == 0 && first.appends.empty(), "rejections: count == 0 changes no state");

    // One frame with the wrong length.
    {
        auto bad = makePayloads(3, 4, 2, 0);
        bad[1].resize(6); // Expected 4 * 2 == 8 bytes.
        check(!tracks.push(framesFor(bad), 4, 0), "rejections: one frame with wrong length fails");
        check(tracks.status().accepted == 0 && first.appends.empty() && second.appends.empty() &&
                  third.appends.empty(),
              "rejections: wrong length appends nothing");
        check(tracks.status().phase == MultiTrackPhase::running, "rejections: wrong length leaves run running");
    }

    check(tracks.push(framesFor(sample), 4, 0), "rejections: valid first batch");
    check(!tracks.push(framesFor(sample), 4, 0), "rejections: duplicate firstFrame fails");
    check(tracks.status().accepted == 4, "rejections: duplicate firstFrame leaves accepted unchanged");
    check(!tracks.push(framesFor(makePayloads(3, 4, 2, 8)), 4, 8), "rejections: out-of-order firstFrame fails");
    check(tracks.status().accepted == 4, "rejections: out-of-order firstFrame leaves accepted unchanged");
    check(tracks.status().phase == MultiTrackPhase::running, "rejections: bad frames leave run running");
    check(first.appends.size() == 1 && second.appends.size() == 1 && third.appends.size() == 1,
          "rejections: rejected pushes append nothing");
    check(first.seals.empty() && second.seals.empty() && third.seals.empty(),
          "rejections: rejected pushes seal nothing");

    check(tracks.push(framesFor(makePayloads(3, 4, 2, 4)), 4, 4), "rejections: valid second batch after rejections");
    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete, "rejections: run completes after rejections");
    check(done.reason == MultiTrackError::none,
          "rejections: complete after duplicate attempt still has reason none");
    check(done.written[0] == 8 && done.written[1] == 8 && done.written[2] == 8,
          "rejections: written is 8 for all tracks");

    // Overflow: fill the capacity exactly, then one more frame fails.
    {
        RecordingSink sink;
        MultiTrack capacity(2);
        check(capacity.addTrack("only", &sink), "rejections: overflow add track");
        check(capacity.begin(), "rejections: overflow begin");
        check(capacity.push(framesFor(makePayloads(1, 32768, 2, 0)), 32768, 0),
              "rejections: overflow first 32768-frame batch succeeds");
        check(capacity.push(framesFor(makePayloads(1, 32768, 2, 32768)), 32768, 32768),
              "rejections: overflow batch filling capacity succeeds");
        check(capacity.status().accepted == kMultiTrackCapacityFrames,
              "rejections: overflow accepted reaches capacity");
        check(!capacity.push(framesFor(makePayloads(1, 1, 2, kMultiTrackCapacityFrames)), 1,
                             kMultiTrackCapacityFrames),
              "rejections: push beyond capacity fails");
        const MultiTrackStatus failed = capacity.status();
        check(failed.phase == MultiTrackPhase::failed, "rejections: overflow phase is failed");
        check(failed.reason == MultiTrackError::capacity, "rejections: overflow reason is capacity");
        check(failed.accepted == kMultiTrackCapacityFrames, "rejections: overflow accepted unchanged");
        check(sink.seals == std::vector<std::uint32_t>{kMultiTrackCapacityFrames},
              "rejections: overflow sink sealed exactly once at capacity");
    }
}

void secondSinkPartialFailure() {
    RecordingSink first, second, third;
    second.failOnCall = 2; // Fail on the second batch.
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "secondSinkPartialFailure: add first track");
    check(tracks.addTrack("second", &second), "secondSinkPartialFailure: add second track");
    check(tracks.addTrack("third", &third), "secondSinkPartialFailure: add third track");
    check(tracks.begin(), "secondSinkPartialFailure: begin");

    const auto batch1 = makePayloads(3, 4, 2, 0);
    check(tracks.push(framesFor(batch1), 4, 0), "secondSinkPartialFailure: first batch succeeds");
    const auto batch2 = makePayloads(3, 4, 2, 4);
    check(!tracks.push(framesFor(batch2), 4, 4), "secondSinkPartialFailure: second push returns false");

    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "secondSinkPartialFailure: phase is failed");
    check(failed.reason == MultiTrackError::sink, "secondSinkPartialFailure: reason is sink");
    check(failed.accepted == 4, "secondSinkPartialFailure: accepted stays at first batch");
    check(failed.committed == 4, "secondSinkPartialFailure: committed is last common accepted");
    check(failed.written[0] == 8 && failed.written[1] == 4 && failed.written[2] == 8,
          "secondSinkPartialFailure: written counts only successful appends");
    check(failed.recovered, "secondSinkPartialFailure: recovered is true (all seals succeeded)");
    check(first.seals == std::vector<std::uint32_t>{4} && second.seals == std::vector<std::uint32_t>{4} &&
              third.seals == std::vector<std::uint32_t>{4},
          "secondSinkPartialFailure: every sink sealed exactly once with committed 4");
    expectAppends(first, {batch1[0], batch2[0]}, {0, 4}, "secondSinkPartialFailure: sink 0 wrote batch 2");
    expectAppends(third, {batch1[2], batch2[2]}, {0, 4}, "secondSinkPartialFailure: sink 2 wrote batch 2");

    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::failed,
          "secondSinkPartialFailure: finish does not change failed to complete");
    check(tracks.status().reason == MultiTrackError::sink,
          "secondSinkPartialFailure: finish keeps sink reason");
    check(first.seals.size() == 1 && second.seals.size() == 1 && third.seals.size() == 1,
          "secondSinkPartialFailure: finish does not reseal");
}

void sealFailureNotComplete() {
    RecordingSink first, second, third;
    second.failSeal = true;
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "sealFailureNotComplete: add first track");
    check(tracks.addTrack("second", &second), "sealFailureNotComplete: add second track");
    check(tracks.addTrack("third", &third), "sealFailureNotComplete: add third track");
    check(tracks.begin(), "sealFailureNotComplete: begin");
    const auto batch = makePayloads(3, 4, 2, 0);
    check(tracks.push(framesFor(batch), 4, 0), "sealFailureNotComplete: batch succeeds");

    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::failed, "sealFailureNotComplete: phase is failed, not complete");
    check(done.reason == MultiTrackError::sink, "sealFailureNotComplete: reason is sink");
    check(!done.recovered, "sealFailureNotComplete: recovered is false");
    check(done.accepted == 4 && done.committed == 4,
          "sealFailureNotComplete: committed == accepted (requested prefix)");
    check(done.written[0] == 4 && done.written[1] == 4 && done.written[2] == 4,
          "sealFailureNotComplete: all appends were written");
    check(first.seals == std::vector<std::uint32_t>{4} && second.seals == std::vector<std::uint32_t>{4} &&
              third.seals == std::vector<std::uint32_t>{4},
          "sealFailureNotComplete: other seals still called exactly once");
}

void cancelMidRun() {
    RecordingSink first, second, third;
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "cancelMidRun: add first track");
    check(tracks.addTrack("second", &second), "cancelMidRun: add second track");
    check(tracks.addTrack("third", &third), "cancelMidRun: add third track");
    check(tracks.begin(), "cancelMidRun: begin");
    check(tracks.push(framesFor(makePayloads(3, 4, 2, 0)), 4, 0), "cancelMidRun: push first batch");

    tracks.cancel();
    const MultiTrackStatus cancelled = tracks.status();
    check(cancelled.phase == MultiTrackPhase::cancelled, "cancelMidRun: phase is cancelled");
    check(cancelled.accepted == 4, "cancelMidRun: accepted keeps first batch");
    check(cancelled.committed == 4, "cancelMidRun: committed == accepted");
    check(cancelled.recovered, "cancelMidRun: recovered is true");
    check(first.seals == std::vector<std::uint32_t>{4} && second.seals == std::vector<std::uint32_t>{4} &&
              third.seals == std::vector<std::uint32_t>{4},
          "cancelMidRun: sealed once with committed == accepted");
    check(!tracks.push(framesFor(makePayloads(3, 4, 2, 4)), 4, 4), "cancelMidRun: subsequent push fails");
    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::cancelled, "cancelMidRun: finish does not change cancelled");
    check(first.seals.size() == 1 && second.seals.size() == 1 && third.seals.size() == 1,
          "cancelMidRun: finish does not reseal");

    // Cancel with a failing seal fails the run instead of cancelling.
    {
        RecordingSink a, b;
        b.failSeal = true;
        MultiTrack failing(2);
        check(failing.addTrack("a", &a) && failing.addTrack("b", &b), "cancelMidRun: failing-seal add tracks");
        check(failing.begin(), "cancelMidRun: failing-seal begin");
        check(failing.push(framesFor(makePayloads(2, 4, 2, 0)), 4, 0), "cancelMidRun: failing-seal push");
        failing.cancel();
        const MultiTrackStatus failed = failing.status();
        check(failed.phase == MultiTrackPhase::failed, "cancelMidRun: failing seal on cancel fails, not cancels");
        check(failed.reason == MultiTrackError::sink, "cancelMidRun: failing-seal cancel reason is sink");
        check(!failed.recovered, "cancelMidRun: failing-seal cancel recovered is false");
        check(a.seals == std::vector<std::uint32_t>{4} && b.seals == std::vector<std::uint32_t>{4},
              "cancelMidRun: failing-seal cancel still seals both exactly once");
    }
}

void finishEmpty() {
    RecordingSink first, second, third;
    MultiTrack tracks(2);
    check(tracks.addTrack("first", &first), "finishEmpty: add first track");
    check(tracks.addTrack("second", &second), "finishEmpty: add second track");
    check(tracks.addTrack("third", &third), "finishEmpty: add third track");
    check(tracks.begin(), "finishEmpty: begin");
    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete, "finishEmpty: finish with accepted 0 completes");
    check(done.reason == MultiTrackError::none, "finishEmpty: reason is none");
    check(done.recovered, "finishEmpty: recovered is true");
    check(done.accepted == 0 && done.committed == 0, "finishEmpty: accepted == committed == 0");
    check(done.written[0] == 0 && done.written[1] == 0 && done.written[2] == 0,
          "finishEmpty: written is {0, 0, 0}");
    check(first.seals == std::vector<std::uint32_t>{0} && second.seals == std::vector<std::uint32_t>{0} &&
              third.seals == std::vector<std::uint32_t>{0},
          "finishEmpty: each sink sealed exactly once with committed 0");
}

} // namespace

int main() {
    threeIndependentTracks();
    muteOneTrack();
    rejections();
    secondSinkPartialFailure();
    sealFailureNotComplete();
    cancelMidRun();
    finishEmpty();
    std::cout << "Multitrack passed: 7 tests (threeIndependentTracks, muteOneTrack, rejections, "
                 "secondSinkPartialFailure, sealFailureNotComplete, cancelMidRun, finishEmpty).\n";
    return 0;
}
