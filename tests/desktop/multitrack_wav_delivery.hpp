// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-only, device-free delivery gate for the disposable multitrack
// WAV fixtures. It validates the exact RIFF/fmt/data/fwck layout
// emitted by DisposableWavSink and requires 2..3 tracks to agree on
// origin frame, sample rate, bytes per frame, committed frames, and
// the real RIFF/data lengths.
//
// It is bounded, allocation-free and strictly read-only over
// caller-provided byte spans: it never opens a path, file, device or
// session and never patches or repairs input bytes. Agreement here is
// only delivery consistency between caller-declared metadata; it does
// not prove that two captures came from the same real clock, and it
// grants no take authorization.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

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
    origin_mismatch,
    rate_mismatch,
    bytes_per_frame_mismatch,
    committed_frames_mismatch,
    riff_length_mismatch,
    data_length_mismatch,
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
        case WavDeliveryError::origin_mismatch: return "origin_mismatch";
        case WavDeliveryError::rate_mismatch: return "rate_mismatch";
        case WavDeliveryError::bytes_per_frame_mismatch: return "bytes_per_frame_mismatch";
        case WavDeliveryError::committed_frames_mismatch: return "committed_frames_mismatch";
        case WavDeliveryError::riff_length_mismatch: return "riff_length_mismatch";
        case WavDeliveryError::data_length_mismatch: return "data_length_mismatch";
    }
    return "unknown";
}

struct WavDeliveryInfo {
    std::uint32_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint32_t bytesPerFrame = 0;
    std::uint32_t originFrame = 0;
    std::uint32_t committedFrames = 0;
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

    info = WavDeliveryInfo{channels, sampleRate, bytesPerFrame, origin, committed,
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

} // namespace fw::test
