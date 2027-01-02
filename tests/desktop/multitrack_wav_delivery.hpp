// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-only, device-free delivery gates for the disposable multitrack
// WAV fixtures. Both validate the exact RIFF/fmt/data/fwck layout
// emitted by DisposableWavSink and require 2..3 tracks to agree on
// origin frame, sample rate, bytes per frame, committed frames, and
// the real RIFF/data lengths. The fwck origin and committed fields are
// checked as a bounded 64-bit absolute metadata interval [origin,
// origin + committed), with committed bounded by the real take frame
// ceiling and the exclusive end kept within the uint32 frame space.
// That range is trusted file metadata only, never a clock proof, file
// provenance or authorization.
//
// validateWavDelivery() is the legacy metadata-consistency gate: it
// receives only byte spans, so it cannot distinguish two role slots
// that point at the same span, nor a reversed Programme/Host order
// when every artifact carries identical metadata. It stays a pure
// consistency check for existing callers.
//
// validateWavDeliveryRoster() adds the explicit expected ordered
// TrackKind roster and a caller-declared opaque identity per artifact.
// It rejects duplicate or unknown roles, a count or order mismatch, a
// missing or repeated identity, and overlapping span aliases before
// reusing validateWavDelivery() for metadata consistency. Two genuinely
// independent artifacts with byte-identical silent data remain valid
// when their opaque identities differ and their spans do not overlap.
//
// Both gates are bounded, allocation-free and strictly read-only over
// caller-provided byte spans: they never open a path, file, device or
// session, never derive identity from a pointer or parsed metadata,
// and never patch or repair input bytes. WavArtifactIdentity is only
// an opaque test token supplied by the caller; it is not a path,
// pointer, file handle, content digest or OS file identity, and
// neither it nor the parsed metadata proves real file provenance,
// same-clock capture or take authorization. Non-overlapping spans
// likewise do not prove two independent files. A real host/file
// integration must establish that separately.
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

#include "audio/take_authorization.hpp"

namespace fw::test {

inline constexpr std::size_t kMaxWavDeliveryTracks = 3;

enum class WavDeliveryError {
    none = 0,
    too_few_tracks,
    too_many_tracks,
    truncated,
    riff_tag,
    wave_tag,
    riff_size,
    fmt_chunk,
    fmt_fields,
    data_chunk,
    data_size,
    fwck_missing,
    fwck_size,
    fwck_fields,
    committed_out_of_range,
    absolute_interval_overflow,
    origin_mismatch,
    rate_mismatch,
    bytes_per_frame_mismatch,
    committed_frames_mismatch,
    riff_length_mismatch,
    data_length_mismatch,
    roster_unknown_role,
    roster_duplicate_role,
    artifact_count_mismatch,
    artifact_unknown_role,
    artifact_duplicate_role,
    artifact_order_mismatch,
    artifact_identity_missing,
    artifact_identity_duplicate,
    artifact_alias,
};

inline constexpr std::string_view wavDeliveryErrorName(WavDeliveryError error) noexcept {
    switch (error) {
        case WavDeliveryError::none: return "none";
        case WavDeliveryError::too_few_tracks: return "too_few_tracks";
        case WavDeliveryError::too_many_tracks: return "too_many_tracks";
        case WavDeliveryError::truncated: return "truncated";
        case WavDeliveryError::riff_tag: return "riff_tag";
        case WavDeliveryError::wave_tag: return "wave_tag";
        case WavDeliveryError::riff_size: return "riff_size";
        case WavDeliveryError::fmt_chunk: return "fmt_chunk";
        case WavDeliveryError::fmt_fields: return "fmt_fields";
        case WavDeliveryError::data_chunk: return "data_chunk";
        case WavDeliveryError::data_size: return "data_size";
        case WavDeliveryError::fwck_missing: return "fwck_missing";
        case WavDeliveryError::fwck_size: return "fwck_size";
        case WavDeliveryError::fwck_fields: return "fwck_fields";
        case WavDeliveryError::committed_out_of_range: return "committed_out_of_range";
        case WavDeliveryError::absolute_interval_overflow: return "absolute_interval_overflow";
        case WavDeliveryError::origin_mismatch: return "origin_mismatch";
        case WavDeliveryError::rate_mismatch: return "rate_mismatch";
        case WavDeliveryError::bytes_per_frame_mismatch: return "bytes_per_frame_mismatch";
        case WavDeliveryError::committed_frames_mismatch: return "committed_frames_mismatch";
        case WavDeliveryError::riff_length_mismatch: return "riff_length_mismatch";
        case WavDeliveryError::data_length_mismatch: return "data_length_mismatch";
        case WavDeliveryError::roster_unknown_role: return "roster_unknown_role";
        case WavDeliveryError::roster_duplicate_role: return "roster_duplicate_role";
        case WavDeliveryError::artifact_count_mismatch: return "artifact_count_mismatch";
        case WavDeliveryError::artifact_unknown_role: return "artifact_unknown_role";
        case WavDeliveryError::artifact_duplicate_role: return "artifact_duplicate_role";
        case WavDeliveryError::artifact_order_mismatch: return "artifact_order_mismatch";
        case WavDeliveryError::artifact_identity_missing: return "artifact_identity_missing";
        case WavDeliveryError::artifact_identity_duplicate: return "artifact_identity_duplicate";
        case WavDeliveryError::artifact_alias: return "artifact_alias";
    }
    return "unknown";
}

struct WavDeliveryInfo {
    std::uint32_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint32_t bytesPerFrame = 0;
    std::uint32_t originFrame = 0;
    std::uint32_t committedFrames = 0;
    // Trusted readback metadata range only: start is the fwck origin
    // and end is the exclusive 64-bit origin + committed bound.
    std::uint64_t metadataRangeStart = 0;
    std::uint64_t metadataRangeEnd = 0;
    std::uint32_t riffSize = 0;
    std::uint32_t dataBytes = 0;
    std::uint64_t fileBytes = 0;
};

struct WavDeliveryResult {
    bool ok = false;
    WavDeliveryError error = WavDeliveryError::none;
    std::size_t trackIndex = 0; // Failing track for a parse or cross-track mismatch.
    WavDeliveryInfo info{};     // First/common track metadata when parsed.
};

// Separate optional sample-integrity gate. It runs only after the
// O(1) metadata gate has accepted RIFF/fmt/data/fwck. The metadata
// path keeps its bounded O(1) cost; this gate scans finite data only
// when the caller opts in, bounded by kMaxTakeFrames and 2..3 tracks.
// All finite float32 bit patterns (including +/-FLT_MAX, subnormals
// and +/-0 silence) are accepted. NaN, infinity and signaling-NaN
// (quiet bit clear) are reported with distinct failures.
enum class WavSampleError {
    none = 0,
    metadata_invalid,
    nan,
    infinity,
    invalid_float32_format,
};

inline constexpr std::string_view wavSampleErrorName(WavSampleError error) noexcept {
    switch (error) {
        case WavSampleError::none: return "none";
        case WavSampleError::metadata_invalid: return "metadata_invalid";
        case WavSampleError::nan: return "nan";
        case WavSampleError::infinity: return "infinity";
        case WavSampleError::invalid_float32_format: return "invalid_float32_format";
    }
    return "unknown";
}

struct WavSampleResult {
    bool ok = false;
    WavSampleError error = WavSampleError::none;
    WavDeliveryResult delivery{}; // Metadata gate result (O(1)).
    std::size_t trackIndex = 0;   // Failing artifact slot, if any.
    std::uint64_t sampleIndex = 0; // Float32 sample index in that payload.
    std::uint64_t frameIndex = 0;  // Frame index in that payload.
    std::uint32_t channelIndex = 0;
    std::uint64_t scannedTracks = 0;
    std::uint64_t scannedFrames = 0;  // Total frames across scanned tracks.
    std::uint64_t scannedSamples = 0; // Total float samples across scanned tracks.
};

// Opaque caller-supplied test identity for one delivered artifact
// presentation. Zero is unset and rejected. It is intentionally a
// plain token, never derived from a span pointer, path or WAV metadata;
// it is not a real file identity or authorization.
struct WavArtifactIdentity {
    std::uint64_t token = 0;
    friend constexpr bool operator==(const WavArtifactIdentity&,
                                     const WavArtifactIdentity&) = default;
};

// One caller-declared delivery slot for the stronger roster gate. The
// role is an explicit TrackKind label, not a filename or metadata
// guess; bytes is the actual read-only artifact span to validate.
struct WavDeliveryArtifact {
    take_authorization::TrackKind role = take_authorization::TrackKind::Programme;
    WavArtifactIdentity identity{};
    std::span<const std::uint8_t> bytes{};
    // Prepare/owner identity this artifact was actually read from
    // (issuer + generation). Default zero means unbound and is refused
    // by generation-bound manifest checks.
    take_authorization::TakeOwnerIdentity owner{};
};

namespace wav_delivery_detail {

inline std::uint16_t readU16(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept {
    return static_cast<std::uint16_t>(bytes[offset]) |
           (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

inline std::uint32_t readU32(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

inline bool tagIs(std::span<const std::uint8_t> bytes, std::size_t offset,
                  const char* tag) noexcept {
    return bytes[offset] == static_cast<std::uint8_t>(tag[0]) &&
           bytes[offset + 1] == static_cast<std::uint8_t>(tag[1]) &&
           bytes[offset + 2] == static_cast<std::uint8_t>(tag[2]) &&
           bytes[offset + 3] == static_cast<std::uint8_t>(tag[3]);
}

inline bool parseWavArtifact(std::span<const std::uint8_t> bytes, WavDeliveryInfo& info,
                             WavDeliveryError& error) noexcept {
    const auto fail = [&](WavDeliveryError reason) {
        error = reason;
        return false;
    };
    if (bytes.size() < 44) return fail(WavDeliveryError::truncated);
    if (!tagIs(bytes, 0, "RIFF")) return fail(WavDeliveryError::riff_tag);
    if (!tagIs(bytes, 8, "WAVE")) return fail(WavDeliveryError::wave_tag);
    const std::uint64_t riffSize = readU32(bytes, 4);
    if (riffSize < 36) return fail(WavDeliveryError::riff_size);
    if (riffSize + 8 > bytes.size()) return fail(WavDeliveryError::truncated);
    if (riffSize + 8 != bytes.size()) return fail(WavDeliveryError::riff_size);

    if (!tagIs(bytes, 12, "fmt ") || readU32(bytes, 16) != 16)
        return fail(WavDeliveryError::fmt_chunk);
    const std::uint32_t format = readU16(bytes, 20);
    const std::uint32_t channels = readU16(bytes, 22);
    const std::uint32_t sampleRate = readU32(bytes, 24);
    const std::uint32_t byteRate = readU32(bytes, 28);
    const std::uint32_t blockAlign = readU16(bytes, 32);
    const std::uint32_t bits = readU16(bytes, 34);
    if (format != 3 || bits != 32 || (channels != 1 && channels != 2) || sampleRate == 0 ||
        blockAlign != channels * 4 ||
        static_cast<std::uint64_t>(byteRate) !=
            static_cast<std::uint64_t>(sampleRate) * blockAlign)
        return fail(WavDeliveryError::fmt_fields);
    const std::uint32_t bytesPerFrame = blockAlign;

    if (!tagIs(bytes, 36, "data")) return fail(WavDeliveryError::data_chunk);
    const std::uint32_t dataBytes = readU32(bytes, 40);
    if (dataBytes % bytesPerFrame != 0) return fail(WavDeliveryError::data_size);
    const std::uint64_t dataEnd = 44U + static_cast<std::uint64_t>(dataBytes);
    if (dataEnd > bytes.size()) return fail(WavDeliveryError::truncated);
    if (bytes.size() == dataEnd) return fail(WavDeliveryError::fwck_missing);
    if (dataEnd + 8 > bytes.size()) return fail(WavDeliveryError::truncated);
    const std::size_t fwck = static_cast<std::size_t>(dataEnd);
    if (!tagIs(bytes, fwck, "fwck")) return fail(WavDeliveryError::fwck_missing);
    if (readU32(bytes, fwck + 4) != 16) return fail(WavDeliveryError::fwck_size);
    if (dataEnd + 24 > bytes.size()) return fail(WavDeliveryError::truncated);
    if (riffSize != 36U + static_cast<std::uint64_t>(dataBytes) + 24U)
        return fail(WavDeliveryError::riff_size);
    if (bytes.size() != dataEnd + 24) return fail(WavDeliveryError::riff_size);

    const std::uint32_t origin = readU32(bytes, fwck + 8);
    const std::uint32_t fwckRate = readU32(bytes, fwck + 12);
    const std::uint32_t fwckBytesPerFrame = readU32(bytes, fwck + 16);
    const std::uint32_t committed = readU32(bytes, fwck + 20);
    if (fwckRate != sampleRate || fwckBytesPerFrame != bytesPerFrame ||
        committed != dataBytes / bytesPerFrame)
        return fail(WavDeliveryError::fwck_fields);
    if (committed > take_authorization::kMaxTakeFrames)
        return fail(WavDeliveryError::committed_out_of_range);
    const std::uint64_t rangeStart = static_cast<std::uint64_t>(origin);
    const std::uint64_t rangeEnd = rangeStart + static_cast<std::uint64_t>(committed);
    if (rangeEnd > (std::uint64_t{1} << 32))
        return fail(WavDeliveryError::absolute_interval_overflow);

    info = WavDeliveryInfo{channels, sampleRate, bytesPerFrame, origin, committed,
                           rangeStart, rangeEnd,
                           static_cast<std::uint32_t>(riffSize), dataBytes,
                           static_cast<std::uint64_t>(bytes.size())};
    error = WavDeliveryError::none;
    return true;
}

} // namespace wav_delivery_detail

inline WavDeliveryResult validateWavDelivery(
    std::span<const std::span<const std::uint8_t>> tracks) noexcept {
    WavDeliveryResult result;
    if (tracks.size() < 2) {
        result.error = WavDeliveryError::too_few_tracks;
        return result;
    }
    if (tracks.size() > kMaxWavDeliveryTracks) {
        result.error = WavDeliveryError::too_many_tracks;
        return result;
    }
    WavDeliveryInfo common;
    if (!wav_delivery_detail::parseWavArtifact(tracks[0], common, result.error)) return result;

    for (std::size_t i = 1; i < tracks.size(); ++i) {
        WavDeliveryInfo current;
        if (!wav_delivery_detail::parseWavArtifact(tracks[i], current, result.error)) {
            result.trackIndex = i;
            return result;
        }
        const auto mismatch = [&](WavDeliveryError reason) {
            result.error = reason;
            result.trackIndex = i;
            return result;
        };
        if (current.originFrame != common.originFrame)
            return mismatch(WavDeliveryError::origin_mismatch);
        if (current.sampleRate != common.sampleRate)
            return mismatch(WavDeliveryError::rate_mismatch);
        if (current.bytesPerFrame != common.bytesPerFrame)
            return mismatch(WavDeliveryError::bytes_per_frame_mismatch);
        if (current.committedFrames != common.committedFrames)
            return mismatch(WavDeliveryError::committed_frames_mismatch);
        if (current.riffSize != common.riffSize)
            return mismatch(WavDeliveryError::riff_length_mismatch);
        if (current.dataBytes != common.dataBytes)
            return mismatch(WavDeliveryError::data_length_mismatch);
    }
    result.ok = true;
    result.error = WavDeliveryError::none;
    result.info = common;
    return result;
}

inline WavSampleResult validateWavSampleIntegrity(
    std::span<const std::span<const std::uint8_t>> tracks) noexcept {
    WavSampleResult result;
    result.delivery = validateWavDelivery(tracks);
    if (!result.delivery.ok) {
        result.error = WavSampleError::metadata_invalid;
        result.trackIndex = result.delivery.trackIndex;
        return result;
    }
    const WavDeliveryInfo& info = result.delivery.info;
    const std::uint64_t maxScanBytes =
        static_cast<std::uint64_t>(take_authorization::kMaxTakeFrames) *
        static_cast<std::uint64_t>(info.bytesPerFrame);
    if (tracks.size() < 2 || tracks.size() > kMaxWavDeliveryTracks ||
        info.committedFrames > take_authorization::kMaxTakeFrames ||
        static_cast<std::uint64_t>(info.dataBytes) > maxScanBytes) {
        result.error = WavSampleError::metadata_invalid;
        return result;
    }
    const std::uint32_t channels = info.bytesPerFrame / 4;
    const std::uint64_t sampleCount = static_cast<std::uint64_t>(info.dataBytes) / 4;
    for (std::size_t t = 0; t < tracks.size(); ++t) {
        const auto payload = tracks[t].subspan(44, info.dataBytes);
        for (std::uint64_t sample = 0; sample < sampleCount; ++sample) {
            const std::uint32_t bits =
                wav_delivery_detail::readU32(payload, static_cast<std::size_t>(sample * 4));
            const std::uint32_t exponent = (bits >> 23) & 0xFFu;
            const std::uint32_t mantissa = bits & 0x7FFFFFu;
            if (exponent == 0xFFu) {
                result.trackIndex = t;
                result.sampleIndex = sample;
                result.frameIndex = sample / channels;
                result.channelIndex = static_cast<std::uint32_t>(sample % channels);
                if (mantissa == 0) {
                    result.error = WavSampleError::infinity;
                } else if ((mantissa & 0x00400000u) == 0) {
                    result.error = WavSampleError::invalid_float32_format;
                } else {
                    result.error = WavSampleError::nan;
                }
                return result;
            }
            ++result.scannedSamples;
        }
        ++result.scannedTracks;
        result.scannedFrames += info.committedFrames;
    }
    result.ok = true;
    result.error = WavSampleError::none;
    return result;
}

namespace wav_delivery_detail {

inline bool spansAlias(std::span<const std::uint8_t> left,
                       std::span<const std::uint8_t> right) noexcept {
    if (left.empty() || right.empty()) return false;
    // Compare half-open byte ranges with std::less's strict total order
    // rather than integer address addition, so a pointer near the top of
    // the address space cannot wrap and hide an overlap.
    const std::less<const std::uint8_t*> less;
    return less(left.data(), right.data() + right.size()) &&
           less(right.data(), left.data() + left.size());
}

} // namespace wav_delivery_detail

// Stronger read-only delivery check: the explicit expected ordered
// TrackKind roster must match the delivered artifact roles slot by
// slot, every artifact identity must be non-zero and unique, and no
// two spans may overlap or share an alias. Only after those checks
// does it delegate shared origin/rate/bytes/frames/length agreement to
// validateWavDelivery(). trackIndex names the failing expected/per-
// artifact slot (or the first missing/extra slot on a count mismatch).
inline WavDeliveryResult validateWavDeliveryRoster(
    std::span<const take_authorization::TrackKind> expectedRoster,
    std::span<const WavDeliveryArtifact> artifacts) noexcept {
    using take_authorization::TrackKind;
    using take_authorization::isValidTrackKind;
    WavDeliveryResult result;
    if (expectedRoster.size() < 2) {
        result.error = WavDeliveryError::too_few_tracks;
        return result;
    }
    if (expectedRoster.size() > kMaxWavDeliveryTracks) {
        result.error = WavDeliveryError::too_many_tracks;
        return result;
    }
    for (std::size_t i = 0; i < expectedRoster.size(); ++i) {
        if (!isValidTrackKind(expectedRoster[i])) {
            result.error = WavDeliveryError::roster_unknown_role;
            result.trackIndex = i;
            return result;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (expectedRoster[j] == expectedRoster[i]) {
                result.error = WavDeliveryError::roster_duplicate_role;
                result.trackIndex = i;
                return result;
            }
        }
    }
    if (artifacts.size() != expectedRoster.size()) {
        result.error = WavDeliveryError::artifact_count_mismatch;
        result.trackIndex = artifacts.size() < expectedRoster.size() ? artifacts.size()
                                                                    : expectedRoster.size();
        return result;
    }
    for (std::size_t i = 0; i < artifacts.size(); ++i) {
        const TrackKind role = artifacts[i].role;
        if (!isValidTrackKind(role)) {
            result.error = WavDeliveryError::artifact_unknown_role;
            result.trackIndex = i;
            return result;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (artifacts[j].role == role) {
                result.error = WavDeliveryError::artifact_duplicate_role;
                result.trackIndex = i;
                return result;
            }
        }
        if (role != expectedRoster[i]) {
            result.error = WavDeliveryError::artifact_order_mismatch;
            result.trackIndex = i;
            return result;
        }
        if (artifacts[i].identity.token == 0) {
            result.error = WavDeliveryError::artifact_identity_missing;
            result.trackIndex = i;
            return result;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (artifacts[j].identity == artifacts[i].identity) {
                result.error = WavDeliveryError::artifact_identity_duplicate;
                result.trackIndex = i;
                return result;
            }
            if (wav_delivery_detail::spansAlias(artifacts[j].bytes, artifacts[i].bytes)) {
                result.error = WavDeliveryError::artifact_alias;
                result.trackIndex = i;
                return result;
            }
        }
    }
    std::array<std::span<const std::uint8_t>, kMaxWavDeliveryTracks> bytes{};
    for (std::size_t i = 0; i < artifacts.size(); ++i) bytes[i] = artifacts[i].bytes;
    return validateWavDelivery(
        std::span<const std::span<const std::uint8_t>>(bytes.data(), artifacts.size()));
}

} // namespace fw::test
