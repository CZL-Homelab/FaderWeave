// SPDX-License-Identifier: AGPL-3.0-only
#include "multitrack.hpp"

#include <algorithm>
#include <vector>

namespace fw {

MultiTrack::MultiTrack(std::uint32_t bytesPerFrame) : bytesPerFrame_(bytesPerFrame) {}

bool MultiTrack::addTrack(std::string_view id, MultiTrackSink* sink) {
    if (phase_ != MultiTrackPhase::idle || !sink || id.empty() || count_ >= kMaxMultiTracks) return false;
    const auto existing = tracks_.begin();
    if (std::any_of(existing, existing + static_cast<std::ptrdiff_t>(count_),
                    [&](const Track& track) { return track.id == id; })) {
        reason_ = MultiTrackError::duplicate_track;
        return false;
    }
    if (std::any_of(existing, existing + static_cast<std::ptrdiff_t>(count_),
                    [&](const Track& track) { return track.sink == sink; })) {
        reason_ = MultiTrackError::duplicate_sink;
        return false;
    }
    tracks_[count_] = Track{std::string(id), sink, false, 0};
    ++count_;
    return true;
}

bool MultiTrack::begin() {
    if (phase_ != MultiTrackPhase::idle || count_ == 0 ||
        bytesPerFrame_ == 0 || bytesPerFrame_ > kMaxBytesPerFrame) {
        if (bytesPerFrame_ == 0 || bytesPerFrame_ > kMaxBytesPerFrame) reason_ = MultiTrackError::bad_frame_range;
        return false;
    }
    // Clear any rejection reason recorded while registering tracks, so a
    // later complete never carries a stale duplicate-track reason.
    reason_ = MultiTrackError::none;
    committed_ = 0;
    recovered_ = false;
    sealed_ = false;
    phase_ = MultiTrackPhase::running;
    return true;
}

bool MultiTrack::push(std::span<const MultiTrackFrame> frames, std::uint32_t count, std::uint32_t firstFrame) {
    if (phase_ != MultiTrackPhase::running) return false;
    if (frames.size() != count_ || count == 0 || firstFrame != accepted_) return false;
    // Capacity first, before any count * bytesPerFrame arithmetic.
    // Subtraction form: accepted_ never exceeds the cap, so this cannot
    // overflow where accepted_ + count could.
    if (count > kMultiTrackCapacityFrames - accepted_) {
        fail(MultiTrackError::capacity);
        return false;
    }
    const std::size_t expected = static_cast<std::size_t>(count) * bytesPerFrame_;
    if (std::any_of(frames.begin(), frames.end(),
                    [&](const MultiTrackFrame& frame) { return frame.bytes.size() != expected; })) return false;
    try {
        std::vector<std::uint8_t> zeros;
        bool ok = true;
        for (std::size_t i = 0; i < count_; ++i) {
            Track& track = tracks_[i];
            std::span<const std::uint8_t> data = frames[i].bytes;
            if (track.muted) {
                if (zeros.empty()) zeros.assign(expected, 0);
                data = zeros;
            }
            // Count only what this track actually accepted, so a partial
            // failure never inflates a track's written count.
            if (track.sink->append(data, firstFrame)) track.written += count;
            else ok = false;
        }
        if (!ok) {
            fail(MultiTrackError::sink);
            return false;
        }
        accepted_ += count;
        return true;
    } catch (...) {
        // An allocation failure while building a muted zero-fill (or any
        // other unexpected exception) must fail closed exactly like a sink
        // fault: seal every sink once to the last common prefix and never
        // advance accepted_.
        fail(MultiTrackError::sink);
        return false;
    }
}

void MultiTrack::setMuted(std::size_t index, bool muted) {
    if (index < count_ && (phase_ == MultiTrackPhase::running || phase_ == MultiTrackPhase::draining))
        tracks_[index].muted = muted;
}

void MultiTrack::finish() {
    if (phase_ != MultiTrackPhase::running) return;
    phase_ = MultiTrackPhase::draining;
    const bool aligned = std::all_of(tracks_.begin(), tracks_.begin() + static_cast<std::ptrdiff_t>(count_),
                                     [&](const Track& track) { return track.written == accepted_; });
    if (!aligned) {
        phase_ = MultiTrackPhase::failed;
        reason_ = MultiTrackError::sink;
        sealAll();
        return;
    }
    if (!sealAll()) {
        phase_ = MultiTrackPhase::failed;
        reason_ = MultiTrackError::sink;
        return;
    }
    phase_ = MultiTrackPhase::complete;
}

void MultiTrack::cancel() {
    if (phase_ != MultiTrackPhase::running && phase_ != MultiTrackPhase::draining) return;
    if (!sealAll()) {
        phase_ = MultiTrackPhase::failed;
        reason_ = MultiTrackError::sink;
        return;
    }
    phase_ = MultiTrackPhase::cancelled;
    reason_ = MultiTrackError::interrupted;
}

void MultiTrack::fail(MultiTrackError reason) {
    if (phase_ == MultiTrackPhase::running) {
        phase_ = MultiTrackPhase::failed;
        reason_ = reason;
        sealAll();
    }
}

bool MultiTrack::sealAll() {
    if (sealed_) return recovered_;
    sealed_ = true;
    committed_ = accepted_;
    bool ok = true;
    for (std::size_t i = 0; i < count_; ++i)
        if (!tracks_[i].sink->seal(committed_)) ok = false;
    recovered_ = ok;
    return ok;
}

MultiTrackStatus MultiTrack::status() const {
    MultiTrackStatus status;
    status.phase = phase_;
    status.reason = reason_;
    status.accepted = accepted_;
    status.committed = committed_;
    status.recovered = recovered_;
    status.tracks = count_;
    for (std::size_t i = 0; i < count_; ++i) status.written[i] = tracks_[i].written;
    return status;
}

} // namespace fw
