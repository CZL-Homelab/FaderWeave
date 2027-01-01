// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/multitrack.hpp"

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
// firstFrame) and how many times seal() was called. A configured
// failOnCall makes that 1-based append invocation return false.
class RecordingSink final : public MultiTrackSink {
public:
    std::vector<AppendRecord> appends;
    std::size_t seals = 0;
    std::size_t failOnCall = 0; // 0 means never fail.
    std::size_t calls = 0;

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override {
        ++calls;
        appends.push_back(AppendRecord{std::vector<std::uint8_t>(bytes.begin(), bytes.end()), firstFrame});
        return failOnCall == 0 || calls != failOnCall;
    }

    void seal() noexcept override { ++seals; }
};

std::vector<std::uint8_t> batch(std::uint32_t count, std::size_t bytesPerFrame, std::uint8_t fill) {
    return std::vector<std::uint8_t>(static_cast<std::size_t>(count) * bytesPerFrame, fill);
}

bool allZero(const std::vector<std::uint8_t>& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t byte) { return byte == 0; });
}

std::vector<std::uint32_t> firstFrames(const RecordingSink& sink) {
    std::vector<std::uint32_t> frames;
    for (const AppendRecord& append : sink.appends) frames.push_back(append.firstFrame);
    return frames;
}

void threeTrackRun() {
    check(kMaxMultiTracks == 3, "kMaxMultiTracks is 3");
    check(kMultiTrackCapacityFrames == 65536, "kMultiTrackCapacityFrames is 65536");

    RecordingSink first, second, third;
    MultiTrack tracks;
    check(tracks.addTrack("first", &first), "add first track");
    check(tracks.addTrack("second", &second), "add second track");
    check(tracks.addTrack("third", &third), "add third track");
    check(tracks.begin(), "begin 3-track run");

    const auto firstBatch = batch(4, 2, 0x10);
    const auto secondBatch = batch(4, 2, 0x20);
    check(tracks.push(firstBatch, 4, 0), "push first batch");
    check(tracks.push(secondBatch, 4, 4), "push second batch");

    const std::vector<std::uint32_t> expectedFrames{0, 4};
    for (const RecordingSink* sink : {&first, &second, &third}) {
        check(sink->appends.size() == 2, "3-track sink saw two batches");
        check(firstFrames(*sink) == expectedFrames, "3-track sinks saw firstFrames 0, 4");
        check(sink->appends[0].bytes == firstBatch, "3-track sink saw first batch bytes");
        check(sink->appends[1].bytes == secondBatch, "3-track sink saw second batch bytes");
        check(sink->seals == 0, "3-track sink not sealed before finish");
    }
    const MultiTrackStatus running = tracks.status();
    check(running.phase == MultiTrackPhase::running, "3-track run still running");
    check(running.accepted == 8, "3-track accepted is 8");
    check(running.tracks == 3, "3-track status reports 3 tracks");
    check(running.written[0] == 8 && running.written[1] == 8 && running.written[2] == 8,
          "3-track written is 8 for all tracks");

    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete, "3-track finish completes");
    check(done.accepted == 8 && done.written[0] == 8 && done.written[1] == 8 && done.written[2] == 8,
          "3-track written == accepted == 8 for all tracks");
    check(first.seals == 1 && second.seals == 1 && third.seals == 1, "3-track sinks sealed exactly once");
    tracks.finish();
    check(first.seals == 1 && second.seals == 1 && third.seals == 1, "3-track second finish does not reseal");
}

void mutedTrack() {
    RecordingSink first, second, third;
    MultiTrack tracks;
    check(tracks.addTrack("first", &first), "muted: add first track");
    check(tracks.addTrack("second", &second), "muted: add second track");
    check(tracks.addTrack("third", &third), "muted: add third track");
    check(tracks.begin(), "muted: begin");
    // Mute after begin, before the first batch.
    tracks.setMuted(1, true);

    const auto firstBatch = batch(4, 2, 0xab);
    check(tracks.push(firstBatch, 4, 0), "muted: push first batch");
    check(first.appends.size() == 1 && first.appends[0].bytes == firstBatch && first.appends[0].firstFrame == 0,
          "muted: unmuted first track saw real bytes");
    check(third.appends.size() == 1 && third.appends[0].bytes == firstBatch && third.appends[0].firstFrame == 0,
          "muted: unmuted third track saw real bytes");
    check(second.appends.size() == 1, "muted: muted track saw one batch");
    check(second.appends[0].firstFrame == 0, "muted: muted track saw same firstFrame");
    check(second.appends[0].bytes.size() == firstBatch.size(), "muted: muted batch has identical length");
    check(allZero(second.appends[0].bytes), "muted: muted batch bytes are all zero");

    tracks.setMuted(1, false);
    const auto secondBatch = batch(4, 2, 0xcd);
    check(tracks.push(secondBatch, 4, 4), "muted: push second batch after unmute");
    check(second.appends.size() == 2 && second.appends[1].firstFrame == 4 &&
              second.appends[1].bytes == secondBatch,
          "muted: unmuted track resumes real bytes on next batch");

    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::complete, "muted: finish completes");
    check(tracks.status().written[1] == 8, "muted: muted track still counts written frames");
    check(first.seals == 1 && second.seals == 1 && third.seals == 1, "muted: sinks sealed exactly once");
}

void rejections() {
    // begin() with no tracks.
    MultiTrack empty;
    check(!empty.begin(), "rejections: begin with 0 tracks fails");
    check(empty.status().phase == MultiTrackPhase::idle, "rejections: empty begin leaves phase idle");

    RecordingSink first, second, third, extra;
    MultiTrack tracks;
    check(!tracks.addTrack("first", nullptr), "rejections: null sink fails");
    check(tracks.addTrack("first", &first), "rejections: add first track");
    check(!tracks.addTrack("first", &second), "rejections: duplicate id fails");
    check(tracks.addTrack("second", &second), "rejections: add second track");
    check(tracks.addTrack("third", &third), "rejections: add third track");
    check(!tracks.addTrack("fourth", &extra), "rejections: 4th addTrack fails");
    check(tracks.status().tracks == 3, "rejections: track count stays 3 after 4th addTrack fails");

    // push before begin.
    const auto sample = batch(4, 2, 0x11);
    check(!tracks.push(sample, 4, 0), "rejections: push before begin fails");
    check(tracks.status().phase == MultiTrackPhase::idle, "rejections: push before begin leaves phase idle");
    check(tracks.status().accepted == 0 && first.appends.empty() && second.appends.empty() &&
              third.appends.empty(),
          "rejections: push before begin changes no state");

    check(tracks.begin(), "rejections: begin");
    check(!tracks.push(batch(1, 2, 0x11), 0, 0), "rejections: count == 0 fails");
    check(!tracks.push(std::vector<std::uint8_t>{1, 2, 3}, 2, 0), "rejections: bytes not divisible by count fails");
    check(tracks.status().accepted == 0 && first.appends.empty(), "rejections: bad batches change no state");

    check(tracks.push(sample, 4, 0), "rejections: valid first batch");
    check(!tracks.push(sample, 4, 0), "rejections: duplicate firstFrame fails");
    check(tracks.status().accepted == 4, "rejections: duplicate firstFrame leaves accepted unchanged");
    check(!tracks.push(sample, 4, 8), "rejections: out-of-order firstFrame fails");
    check(tracks.status().accepted == 4, "rejections: out-of-order firstFrame leaves accepted unchanged");
    check(tracks.status().phase == MultiTrackPhase::running, "rejections: bad frames leave run running");
    check(first.appends.size() == 1 && second.appends.size() == 1 && third.appends.size() == 1,
          "rejections: rejected pushes append nothing");
    check(first.seals == 0 && second.seals == 0 && third.seals == 0, "rejections: rejected pushes seal nothing");

    check(tracks.push(batch(4, 2, 0x22), 4, 4), "rejections: valid second batch after rejections");
    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::complete, "rejections: run completes after rejections");
    check(tracks.status().written[0] == 8 && tracks.status().written[1] == 8 && tracks.status().written[2] == 8,
          "rejections: written is 8 for all tracks");
}

void sinkFailure() {
    RecordingSink first, second, third;
    second.failOnCall = 2; // Fail on the second batch.
    MultiTrack tracks;
    check(tracks.addTrack("first", &first), "sink failure: add first track");
    check(tracks.addTrack("second", &second), "sink failure: add second track");
    check(tracks.addTrack("third", &third), "sink failure: add third track");
    check(tracks.begin(), "sink failure: begin");
    check(tracks.push(batch(4, 2, 0x22), 4, 0), "sink failure: first batch succeeds");

    check(!tracks.push(batch(4, 2, 0x33), 4, 4), "sink failure: second push returns false");
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "sink failure: phase is failed");
    check(failed.reason == MultiTrackError::sink, "sink failure: reason is sink");
    check(failed.accepted == 4, "sink failure: accepted stays at first batch");
    check(failed.written[0] == 8 && failed.written[1] == 4 && failed.written[2] == 8,
          "sink failure: written reflects only successful appends");
    check(first.seals == 1 && second.seals == 1 && third.seals == 1, "sink failure: every sink sealed exactly once");

    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::failed, "sink failure: finish does not change failed to complete");
    check(tracks.status().reason == MultiTrackError::sink, "sink failure: finish keeps sink reason");
    check(first.seals == 1 && second.seals == 1 && third.seals == 1, "sink failure: finish does not reseal");
    check(!tracks.push(batch(4, 2, 0x44), 4, 8), "sink failure: push after failure fails");
}

void overflow() {
    RecordingSink sink;
    MultiTrack tracks;
    check(tracks.addTrack("only", &sink), "overflow: add track");
    check(tracks.begin(), "overflow: begin");
    const auto half = batch(32768, 2, 0x44);
    check(tracks.push(half, 32768, 0), "overflow: first 32768-frame batch succeeds");
    check(tracks.push(half, 32768, 32768), "overflow: batch filling capacity succeeds");
    check(tracks.status().accepted == kMultiTrackCapacityFrames, "overflow: accepted reaches capacity");
    check(tracks.status().written[0] == kMultiTrackCapacityFrames, "overflow: written reaches capacity");

    check(!tracks.push(batch(1, 2, 0x55), 1, kMultiTrackCapacityFrames), "overflow: push beyond capacity fails");
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "overflow: phase is failed");
    check(failed.reason == MultiTrackError::capacity, "overflow: reason is capacity");
    check(failed.accepted == kMultiTrackCapacityFrames, "overflow: accepted unchanged after overflow");
    check(sink.seals == 1, "overflow: sink sealed exactly once");
    check(!tracks.push(batch(1, 2, 0x55), 1, kMultiTrackCapacityFrames), "overflow: push after failure fails");
    check(sink.seals == 1, "overflow: no reseal after failure");
}

void cancelMidRun() {
    RecordingSink first, second;
    MultiTrack tracks;
    check(tracks.addTrack("first", &first), "cancel: add first track");
    check(tracks.addTrack("second", &second), "cancel: add second track");
    check(tracks.begin(), "cancel: begin");
    check(tracks.push(batch(4, 2, 0x66), 4, 0), "cancel: push first batch");

    tracks.cancel();
    check(tracks.status().phase == MultiTrackPhase::cancelled, "cancel: phase is cancelled");
    check(tracks.status().accepted == 4, "cancel: accepted keeps first batch");
    check(first.seals == 1 && second.seals == 1, "cancel: sinks sealed exactly once");
    check(!tracks.push(batch(4, 2, 0x77), 4, 4), "cancel: subsequent push fails");
    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::cancelled, "cancel: finish does not change cancelled");
    check(first.seals == 1 && second.seals == 1, "cancel: finish does not reseal");
}

void finishEmpty() {
    RecordingSink first, second;
    MultiTrack tracks;
    check(tracks.addTrack("first", &first), "finish empty: add first track");
    check(tracks.addTrack("second", &second), "finish empty: add second track");
    check(tracks.begin(), "finish empty: begin");
    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    // All written == accepted == 0, so the header's completion rule holds.
    check(done.phase == MultiTrackPhase::complete, "finish empty: finish with no batches completes");
    check(done.accepted == 0 && done.written[0] == 0 && done.written[1] == 0,
          "finish empty: written == accepted == 0");
    check(first.seals == 1 && second.seals == 1, "finish empty: sinks sealed exactly once");
}

} // namespace

int main() {
    threeTrackRun();
    mutedTrack();
    rejections();
    sinkFailure();
    overflow();
    cancelMidRun();
    finishEmpty();
    std::cout << "Multitrack passed. 3-track runs, muted zeroing, rejections, sink failure, capacity, cancel and empty finish.\n";
    return 0;
}
