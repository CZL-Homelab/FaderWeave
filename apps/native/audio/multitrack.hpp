// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fw {

// Device-free, synchronous multi-track timeline core (R&D only). All tracks
// share one accepted frame counter: every sink receives the same frame
// range for each batch, muted tracks receive zero-filled bytes of identical
// length, and a run only reports complete when every registered track has
// written exactly the accepted count. Any sink or capacity failure marks
// the run failed — partial data is never reported as complete. Sinks are
// caller-owned; this core opens no files, devices or threads and is not
// wired into Recorder or any host.

enum class MultiTrackPhase { idle, running, draining, complete, failed, cancelled };
enum class MultiTrackError { none, too_many_tracks, duplicate_track, bad_frame_range, capacity, sink, interrupted };

inline constexpr std::size_t kMaxMultiTracks = 3;
// Bounded accepted-frame ceiling, mirroring Recorder and the stem-clock
// research model. Overflow fails the run instead of dropping frames.
inline constexpr std::uint32_t kMultiTrackCapacityFrames = 65536;

struct MultiTrackStatus {
    MultiTrackPhase phase = MultiTrackPhase::idle;
    MultiTrackError reason = MultiTrackError::none;
    std::uint32_t accepted = 0; // Common frame count accepted by all tracks.
    std::array<std::uint32_t, kMaxMultiTracks> written{}; // Per registered track.
    std::size_t tracks = 0;
};

class MultiTrackSink {
public:
    virtual ~MultiTrackSink() = default;
    // Append one batch covering frames [firstFrame, firstFrame + frames).
    // Return false on any partial or failed write.
    virtual bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept = 0;
    // Called exactly once per track when the run leaves running/draining,
    // whatever the outcome, so sinks can trim to batch-aligned counts.
    virtual void seal() noexcept = 0;
};

class MultiTrack {
public:
    // Register a track. Returns false with no state change on: zero or
    // more than kMaxMultiTracks tracks, a duplicate id, a null sink, or a
    // call after begin(). Registration order fixes the track index.
    bool addTrack(std::string_view id, MultiTrackSink* sink);
    // Start the run. Requires 1..kMaxMultiTracks registered tracks and the
    // idle phase; otherwise returns false with no state change.
    bool begin();
    // Append one batch of `bytes` covering [firstFrame, firstFrame + count)
    // to every track. Returns false (and, for sink/capacity faults, fails
    // the run) on: wrong phase, firstFrame != accepted (out of order or
    // duplicate), count == 0, bytes not divisible into whole frames, or
    // accepted + count exceeding kMultiTrackCapacityFrames.
    bool push(std::span<const std::uint8_t> bytes, std::uint32_t count, std::uint32_t firstFrame);
    // Applies from the next batch boundary, never mid-batch.
    void setMuted(std::size_t index, bool muted);
    // running -> draining, then complete only if every registered track
    // wrote exactly the accepted count and no failure was recorded.
    void finish();
    // running/draining -> cancelled. Seals every track exactly once.
    void cancel();
    MultiTrackStatus status() const;

private:
    struct Track {
        std::string id;
        MultiTrackSink* sink = nullptr;
        bool muted = false;
        std::uint32_t written = 0;
    };
    void fail(MultiTrackError reason);
    void sealAll();

    std::array<Track, kMaxMultiTracks> tracks_{};
    std::size_t count_ = 0;
    MultiTrackPhase phase_ = MultiTrackPhase::idle;
    MultiTrackError reason_ = MultiTrackError::none;
    std::uint32_t accepted_ = 0;
    bool sealed_ = false;
};

} // namespace fw
