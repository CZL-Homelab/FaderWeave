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
// share one accepted frame counter: each batch carries one payload per
// track for the same frame range, muted tracks receive zero-filled bytes
// of identical length, and a run only reports complete when every
// registered track has written exactly the accepted count. Any sink,
// allocation or capacity failure marks the run failed and seals every sink
// to the last common committed prefix — partial data is never reported as
// complete.
// This core is synchronous and blocking: it has no realtime guarantee and
// no slow-sink timeout; kMultiTrackCapacityFrames is an offline
// total-frame cap for this core, not a production queue. Sinks are
// caller-owned; this core opens no files, devices or threads and is not
// wired into Recorder or any host.

enum class MultiTrackPhase { idle, running, draining, complete, failed, cancelled };
enum class MultiTrackError { none, too_many_tracks, duplicate_track, duplicate_sink, bad_frame_range, capacity, sink, interrupted };

inline constexpr std::size_t kMaxMultiTracks = 3;
// Bounded accepted-frame ceiling, mirroring Recorder and the stem-clock
// research model. Overflow fails the run instead of dropping frames.
inline constexpr std::uint32_t kMultiTrackCapacityFrames = 65536;
inline constexpr std::uint32_t kMaxBytesPerFrame = 8; // e.g. stereo float32.

struct MultiTrackStatus {
    MultiTrackPhase phase = MultiTrackPhase::idle;
    MultiTrackError reason = MultiTrackError::none;
    std::uint32_t accepted = 0; // Common frame count accepted by all tracks.
    // Requested common prefix passed to every seal() call. This is only
    // the value asked for: whether every sink actually truncated to it
    // is reported by `recovered`.
    std::uint32_t committed = 0;
    bool recovered = false; // True only when every seal() returned success.
    std::array<std::uint32_t, kMaxMultiTracks> written{}; // Per registered track.
    std::size_t tracks = 0;
};

struct MultiTrackFrame {
    std::span<const std::uint8_t> bytes; // Length must be count * bytesPerFrame.
};

class MultiTrackSink {
public:
    virtual ~MultiTrackSink() = default;
    // Append one batch covering frames [firstFrame, firstFrame + frames).
    // Return false on any partial or failed write.
    virtual bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept = 0;
    // Seal the sink to the common committed prefix `committed` frames.
    // Called exactly once per track when the run leaves running/draining,
    // whatever the outcome. Return false if the sink cannot truncate or
    // mark itself to that length; a failed seal forbids complete.
    virtual bool seal(std::uint32_t committed) noexcept = 0;
};

class MultiTrack {
public:
    // Fixed bytes per frame for the whole run (1..kMaxBytesPerFrame).
    // An out-of-range value makes begin() fail closed.
    explicit MultiTrack(std::uint32_t bytesPerFrame);
    // Register a track. Returns false with no state change on: zero or
    // more than kMaxMultiTracks tracks, a duplicate id, a duplicate sink
    // object, a null sink, or a call after begin(). Registration order
    // fixes the track index used by push() payloads.
    bool addTrack(std::string_view id, MultiTrackSink* sink);
    // Start the run. Requires 1..kMaxMultiTracks registered tracks, a
    // valid bytesPerFrame, and the idle phase; otherwise returns false
    // with no state change.
    bool begin();
    // Append one batch to every track: frames.size() must equal the
    // registered track count exactly, each frame's bytes must be
    // count * bytesPerFrame long, and all frames share [firstFrame,
    // firstFrame + count). Muted tracks receive zero bytes of identical
    // length instead of their supplied payload. Returns false (and, for
    // sink/allocation/capacity faults, fails the run and seals the common
    // prefix) on: wrong phase, firstFrame != accepted (out of order or
    // duplicate), count == 0, a length mismatch, an allocation failure, or
    // accepted + count exceeding kMultiTrackCapacityFrames.
    bool push(std::span<const MultiTrackFrame> frames, std::uint32_t count, std::uint32_t firstFrame);
    // Applies from the next batch boundary, never mid-batch.
    void setMuted(std::size_t index, bool muted);
    // running -> draining, then complete only if every registered track
    // wrote exactly the accepted count and every seal succeeded.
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
    // Seal every registered track to accepted_ exactly once. Returns
    // false if any seal failed.
    bool sealAll();

    std::uint32_t bytesPerFrame_;
    std::array<Track, kMaxMultiTracks> tracks_{};
    std::size_t count_ = 0;
    MultiTrackPhase phase_ = MultiTrackPhase::idle;
    MultiTrackError reason_ = MultiTrackError::none;
    std::uint32_t accepted_ = 0;
    std::uint32_t committed_ = 0;
    bool recovered_ = false;
    bool sealed_ = false;
};

} // namespace fw
