// SPDX-License-Identifier: AGPL-3.0-only
#include "multitrack.hpp"

#include <algorithm>
#include <vector>

namespace fw {

bool MultiTrack::addTrack(std::string_view id, MultiTrackSink* sink) {
    if (phase_ != MultiTrackPhase::idle || !sink || id.empty() || count_ >= kMaxMultiTracks) return false;
    if (std::any_of(tracks_.begin(), tracks_.begin() + static_cast<std::ptrdiff_t>(count_),
                    [&](const Track& track) { return track.id == id; })) return false;
    tracks_[count_] = Track{std::string(id), sink, false, 0};
    ++count_;
    return true;
}

bool MultiTrack::begin() {
    if (phase_ != MultiTrackPhase::idle || count_ == 0) return false;
    phase_ = MultiTrackPhase::running;
    return true;
}

bool MultiTrack::push(std::span<const std::uint8_t> bytes, std::uint32_t count, std::uint32_t firstFrame) {
    if (phase_ != MultiTrackPhase::running) return false;
    if (count == 0 || firstFrame != accepted_ || bytes.empty() || bytes.size() % count != 0) return false;
    if (accepted_ + count > kMultiTrackCapacityFrames) {
        fail(MultiTrackError::capacity);
        return false;
    }
    std::vector<std::uint8_t> zeros;
    bool ok = true;
    for (std::size_t i = 0; i < count_; ++i) {
        Track& track = tracks_[i];
        std::span<const std::uint8_t> data = bytes;
        if (track.muted) {
            if (zeros.empty()) zeros.assign(bytes.size(), 0);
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
    phase_ = aligned ? MultiTrackPhase::complete : MultiTrackPhase::failed;
    if (!aligned) reason_ = MultiTrackError::sink;
    sealAll();
}

void MultiTrack::cancel() {
    if (phase_ != MultiTrackPhase::running && phase_ != MultiTrackPhase::draining) return;
    phase_ = MultiTrackPhase::cancelled;
    reason_ = MultiTrackError::interrupted;
    sealAll();
}

void MultiTrack::fail(MultiTrackError reason) {
    if (phase_ == MultiTrackPhase::running) {
        phase_ = MultiTrackPhase::failed;
        reason_ = reason;
        sealAll();
    }
}

void MultiTrack::sealAll() {
    if (sealed_) return;
    sealed_ = true;
    for (std::size_t i = 0; i < count_; ++i) tracks_[i].sink->seal();
}

MultiTrackStatus MultiTrack::status() const {
    MultiTrackStatus status;
    status.phase = phase_;
    status.reason = reason_;
    status.accepted = accepted_;
    status.tracks = count_;
    for (std::size_t i = 0; i < count_; ++i) status.written[i] = tracks_[i].written;
    return status;
}

} // namespace fw
