// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for the test-only capture seam frame
// packer. No devices, files, audio or recordings: only in-memory
// fw::Frame values and caller-owned byte buffers. Compile directly:
//   g++ -std=c++20 -Iapps/native tests/desktop/multitrack_capture_seam_tests.cpp -o multitrack_capture_seam_tests
#include "multitrack_capture_seam.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using namespace fw;
using namespace fw::test;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::uint32_t readU32LE(const std::uint8_t* bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

float fromBits(std::uint32_t bits) {
    return std::bit_cast<float>(bits);
}

std::vector<std::uint8_t> sentinel(std::size_t size, std::uint8_t value = 0xA5) {
    return std::vector<std::uint8_t>(size, value);
}

void packsKnownLittleEndianLayout() {
    const std::array<Frame, 2> frames{{
        Frame{1.0f, -2.5f},
        Frame{0.0f, -0.0f},
    }};
    std::vector<std::uint8_t> out(2 * kCaptureBytesPerFrame, 0xCC);
    const FramePackResult result = packStereoFloat32LE(frames, out);
    check(result.ok && result.error == FramePackError::none && result.packedBytes == 16,
          "packer accepts a finite two-frame block");
    check(out[0] == 0x00 && out[1] == 0x00 && out[2] == 0x80 && out[3] == 0x3F,
          "1.0f is encoded little-endian float32 0x3F800000");
    check(readU32LE(out.data() + 4) == 0xC0200000u,
          "-2.5f right sample is encoded as 0xC0200000");
    check(readU32LE(out.data() + 8) == 0x00000000u,
          "+0.0f left sample preserves positive zero bits");
    check(readU32LE(out.data() + 12) == 0x80000000u,
          "-0.0f right sample preserves negative zero bits");
    check(framePackErrorName(FramePackError::none) == "none" &&
              framePackErrorName(FramePackError::non_finite) == "non_finite",
          "packer error names are printable");
}

void preservesFiniteExtremesAndSilenceBitExactly() {
    // Finite extremes, subnormals, both zeros and ordinary finite
    // values must survive bit-for-bit, left then right per frame.
    constexpr std::array<std::uint32_t, 10> kBits{
        0x00000000u, 0x80000000u,
        0x00000001u, 0x80000001u,
        0x007FFFFFu, 0x00800000u,
        0x7F7FFFFFu, 0xFF7FFFFFu,
        0x3F800000u, 0xBF800000u,
    };
    std::array<Frame, 5> frames{};
    for (std::size_t i = 0; i < frames.size(); ++i) {
        frames[i] = Frame{fromBits(kBits[i * 2]), fromBits(kBits[i * 2 + 1])};
    }
    std::array<std::uint8_t, 5 * kCaptureBytesPerFrame> out{};
    out.fill(0x5A);
    const FramePackResult result = packStereoFloat32LE(frames, out);
    check(result.ok && result.packedBytes == out.size(),
          "packer accepts finite extremes, subnormals and signed zeros");
    for (std::size_t i = 0; i < kBits.size(); ++i) {
        const std::uint32_t got = readU32LE(out.data() + i * 4);
        check(got == kBits[i], "finite bit pattern preserved little-endian");
    }

    const std::array<Frame, 4> silence{{{0.0f, 0.0f}, {-0.0f, 0.0f}, {0.0f, -0.0f}, {-0.0f, -0.0f}}};
    std::array<std::uint8_t, 4 * kCaptureBytesPerFrame> silentBytes{};
    silentBytes.fill(0xFF);
    const FramePackResult silent = packStereoFloat32LE(silence, silentBytes);
    check(silent.ok && silent.packedBytes == silentBytes.size(),
          "legal digital silence packs successfully");
    for (std::size_t f = 0; f < silence.size(); ++f) {
        check(readU32LE(silentBytes.data() + f * 8) == (std::signbit(silence[f].l) ? 0x80000000u : 0u),
              "silent left sample keeps only its sign bit");
        check(readU32LE(silentBytes.data() + f * 8 + 4) == (std::signbit(silence[f].r) ? 0x80000000u : 0u),
              "silent right sample keeps only its sign bit");
    }
}

void rejectsShapeCapacityAndOverlapWithoutWriting() {
    const std::array<Frame, 2> frames{{{0.25f, -0.5f}, {0.75f, -1.0f}}};

    // Zero frames and frames above the block cap.
    {
        std::array<std::uint8_t, 8> out{};
        out.fill(0xEE);
        const auto empty = packStereoFloat32LE(std::span<const Frame>{}, out);
        check(!empty.ok && empty.error == FramePackError::bad_size &&
                  empty.packedBytes == 0 && out[0] == 0xEE,
              "empty frame span is rejected without writing");
        std::vector<Frame> tooMany(kMaxCapturePackFrames + 1, Frame{0.0f, 0.0f});
        std::vector<std::uint8_t> bigOut(tooMany.size() * kCaptureBytesPerFrame, 0xEE);
        const auto over = packStereoFloat32LE(tooMany, bigOut);
        check(!over.ok && over.error == FramePackError::bad_size &&
                  std::all_of(bigOut.begin(), bigOut.end(), [](std::uint8_t b) { return b == 0xEE; }),
              "frame count beyond the block cap is rejected without writing");
    }

    // Too-small output capacity and oversized output span.
    {
        std::vector<std::uint8_t> shortOut = sentinel(15);
        const auto capacity = packStereoFloat32LE(frames, shortOut);
        check(!capacity.ok && capacity.error == FramePackError::capacity &&
                  shortOut == sentinel(15),
              "insufficient output capacity is rejected without writing");
        std::vector<std::uint8_t> longOut = sentinel(17);
        const auto oversized = packStereoFloat32LE(frames, longOut);
        check(!oversized.ok && oversized.error == FramePackError::bad_size &&
                  longOut == sentinel(17),
              "oversized output span is rejected as a size mismatch without writing");
    }

    // Exact and partial overlap between input Frame storage and output bytes.
    {
        alignas(Frame) std::array<std::uint8_t, 96> storage{};
        storage.fill(0xA5);
        Frame* frameSlots = reinterpret_cast<Frame*>(storage.data());
        for (std::size_t i = 0; i < frames.size(); ++i)
            ::new (static_cast<void*>(frameSlots + i)) Frame(frames[i]);
        const std::array<std::uint8_t, 96> before = storage;
        const std::span<const Frame> input(frameSlots, frames.size());
        const std::span<std::uint8_t> sameStart(storage.data(), frames.size() * 8);
        const auto exact = packStereoFloat32LE(input, sameStart);
        check(!exact.ok && exact.error == FramePackError::overlap && storage == before,
              "fully overlapping output buffer is rejected without writing");
        const std::span<std::uint8_t> shifted(storage.data() + 4, frames.size() * 8);
        const auto partial = packStereoFloat32LE(input, shifted);
        check(!partial.ok && partial.error == FramePackError::overlap && storage == before,
              "partially overlapping output buffer is rejected without writing");
    }
}

void acceptsAdjacentSpansButRejectsEveryOverlap() {
    // Real boundary regression: the output may start exactly after the
    // input byte range or end exactly before it, but any shared byte
    // (including reverse order and identical in-place spans) is rejected.
    alignas(Frame) std::array<std::uint8_t, 128> storage{};
    storage.fill(0xA5);
    constexpr std::size_t kInputBytes = 2 * sizeof(Frame);
    constexpr std::size_t kOutputBytes = 2 * kCaptureBytesPerFrame;
    const std::array<Frame, 2> source{{{0.25f, -0.5f}, {0.75f, -1.0f}}};

    // Output immediately after the input.
    Frame* first = reinterpret_cast<Frame*>(storage.data());
    for (std::size_t i = 0; i < source.size(); ++i)
        ::new (static_cast<void*>(first + i)) Frame(source[i]);
    const std::span<const Frame> inputAfter(first, source.size());
    const std::span<std::uint8_t> outputAfter(storage.data() + kInputBytes, kOutputBytes);
    const auto after = packStereoFloat32LE(inputAfter, outputAfter);
    check(after.ok && after.error == FramePackError::none &&
              after.packedBytes == kOutputBytes,
          "output adjacent after the input byte range is accepted");
    check(readU32LE(storage.data() + kInputBytes) == 0x3E800000u &&
              readU32LE(storage.data() + kInputBytes + 4) == 0xBF000000u &&
              readU32LE(storage.data() + kInputBytes + 8) == 0x3F400000u &&
              readU32LE(storage.data() + kInputBytes + 12) == 0xBF800000u,
          "adjacent-after pack writes the exact little-endian frame bits");
    check(readU32LE(storage.data() + 0) == 0x3E800000u &&
              readU32LE(storage.data() + 8) == 0x3F400000u,
          "adjacent-after pack leaves the input frame storage untouched");

    // Output immediately before the input (input therefore also starts
    // at a Frame-aligned address after the 16-byte output range).
    storage.fill(0x5A);
    Frame* second = reinterpret_cast<Frame*>(storage.data() + kOutputBytes);
    for (std::size_t i = 0; i < source.size(); ++i)
        ::new (static_cast<void*>(second + i)) Frame(source[i]);
    const std::span<const Frame> inputBefore(second, source.size());
    const std::span<std::uint8_t> outputBefore(storage.data(), kOutputBytes);
    const auto before = packStereoFloat32LE(inputBefore, outputBefore);
    check(before.ok && before.error == FramePackError::none &&
              before.packedBytes == kOutputBytes,
          "output adjacent before the input byte range is accepted");
    check(readU32LE(storage.data()) == 0x3E800000u &&
              readU32LE(storage.data() + 4) == 0xBF000000u &&
              readU32LE(storage.data() + 8) == 0x3F400000u &&
              readU32LE(storage.data() + 12) == 0xBF800000u,
          "adjacent-before pack writes the exact little-endian frame bits");
    check(readU32LE(storage.data() + kOutputBytes) == 0x3E800000u &&
              readU32LE(storage.data() + kOutputBytes + 8) == 0x3F400000u,
          "adjacent-before pack leaves the input frame storage untouched");

    // Same-address and one-byte overlaps on either side are still
    // rejected byte-for-byte untouched.
    for (const std::size_t outputOffset : {std::size_t{32}, std::size_t{33}, std::size_t{31}}) {
        alignas(Frame) std::array<std::uint8_t, 128> guarded{};
        guarded.fill(0xA5);
        Frame* slots = reinterpret_cast<Frame*>(guarded.data() + 32);
        for (std::size_t i = 0; i < source.size(); ++i)
            ::new (static_cast<void*>(slots + i)) Frame(source[i]);
        const std::array<std::uint8_t, 128> snapshot = guarded;
        const std::span<const Frame> input(slots, source.size());
        const std::span<std::uint8_t> output(guarded.data() + outputOffset, kOutputBytes);
        const auto overlap = packStereoFloat32LE(input, output);
        check(!overlap.ok && overlap.error == FramePackError::overlap &&
                  guarded == snapshot,
              "same-address and one-byte overlaps are rejected without writing");
    }

    // Direct endpoint checks cover zero-length and reversed-order spans.
    std::array<std::uint8_t, 32> bytes{};
    const auto* base = bytes.data();
    check(!capture_seam_detail::byteRangesOverlap(base, 0, base, 32),
          "zero-length left span never overlaps");
    check(!capture_seam_detail::byteRangesOverlap(base, 32, base, 0),
          "zero-length right span never overlaps");
    check(!capture_seam_detail::byteRangesOverlap(base, 16, base + 16, 16),
          "left span ending at right begin is adjacent, not overlapping");
    check(!capture_seam_detail::byteRangesOverlap(base + 16, 16, base, 16),
          "right span ending at left begin is adjacent, not overlapping");
    check(capture_seam_detail::byteRangesOverlap(base, 17, base + 16, 16),
          "one shared byte on the left is an overlap");
    check(capture_seam_detail::byteRangesOverlap(base + 16, 16, base, 17),
          "one shared byte on the right is an overlap");
}

void rejectsNonFiniteWithoutPartialWrite() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float snan = fromBits(0x7F800001u);
    const float inf = std::numeric_limits<float>::infinity();
    const float negInf = -inf;
    const std::array<float, 4> badValues{nan, snan, inf, negInf};
    for (const float bad : badValues) {
        for (std::uint32_t channel = 0; channel < 2; ++channel) {
            std::array<Frame, 4> frames{{
                Frame{0.25f, -0.25f},
                Frame{0.5f, -0.5f},
                Frame{0.75f, -0.75f},
                Frame{1.0f, -1.0f},
            }};
            if (channel == 0) frames[2].l = bad;
            else frames[2].r = bad;
            std::vector<std::uint8_t> out = sentinel(frames.size() * kCaptureBytesPerFrame);
            const FramePackResult result = packStereoFloat32LE(frames, out);
            check(!result.ok && result.error == FramePackError::non_finite &&
                      result.frameIndex == 2 && result.channelIndex == channel &&
                      result.packedBytes == 0 && out == sentinel(out.size()),
                  "non-finite sample is rejected at its frame/channel without writing any byte");
        }
    }
    // The first offending sample wins even when a later one is also bad.
    const std::array<Frame, 3> twoBad{{
        {0.0f, 0.0f}, {nan, 0.0f}, {0.0f, inf}}};
    std::vector<std::uint8_t> out = sentinel(3 * kCaptureBytesPerFrame);
    const FramePackResult first = packStereoFloat32LE(twoBad, out);
    check(!first.ok && first.error == FramePackError::non_finite &&
              first.frameIndex == 1 && first.channelIndex == 0 &&
              out == sentinel(out.size()),
          "first non-finite frame/channel is reported and no earlier frame is written");
}

void mapsRelativeCaptureFramesIntoWavAbsoluteOriginRange() {
    const CaptureFrameMapping normal = mapCaptureRelativeFrameRange(480, 4, 4);
    check(normal.ok && normal.error == CaptureFrameMapError::none &&
              normal.absoluteFirstFrame == 484 && normal.absoluteEndFrame == 488,
          "mapping adds the relative offset to the declared origin");
    const CaptureFrameMapping nearMax = mapCaptureRelativeFrameRange(0xFFFFFFFCu, 0, 4);
    check(nearMax.ok && nearMax.error == CaptureFrameMapError::none &&
              nearMax.absoluteFirstFrame == 0xFFFFFFFCULL &&
              nearMax.absoluteEndFrame == 0x100000000ULL,
          "near-UINT32_MAX origin plus count keeps a 64-bit exclusive end");
    const CaptureFrameMapping lastFrame = mapCaptureRelativeFrameRange(0xFFFFFFFFu, 0, 1);
    check(lastFrame.ok && lastFrame.error == CaptureFrameMapError::none &&
              lastFrame.absoluteFirstFrame == 0xFFFFFFFFULL &&
              lastFrame.absoluteEndFrame == 0x100000000ULL,
          "last uint32 frame maps to the 2^32 exclusive boundary without wrapping");
    const CaptureFrameMapping emptyAtMax = mapCaptureRelativeFrameRange(0xFFFFFFFFu, 0, 0);
    check(emptyAtMax.ok && emptyAtMax.error == CaptureFrameMapError::none &&
              emptyAtMax.absoluteFirstFrame == 0xFFFFFFFFULL &&
              emptyAtMax.absoluteEndFrame == 0xFFFFFFFFULL,
          "zero-frame relative block at the last index stays an empty range");

    const CaptureFrameMapping pastOrigin = mapCaptureRelativeFrameRange(0xFFFFFFFCu, 4, 0);
    check(!pastOrigin.ok && pastOrigin.error == CaptureFrameMapError::absolute_overflow &&
              pastOrigin.absoluteFirstFrame == 0 && pastOrigin.absoluteEndFrame == 0 &&
              captureFrameMapErrorName(pastOrigin.error) == "absolute_overflow",
          "relative offset at 2^32 is rejected even for an empty block");
    const CaptureFrameMapping pastCount = mapCaptureRelativeFrameRange(0xFFFFFFFCu, 4, 1);
    check(!pastCount.ok && pastCount.error == CaptureFrameMapError::absolute_overflow &&
              pastCount.absoluteFirstFrame == 0 && pastCount.absoluteEndFrame == 0,
          "boundary overflow is rejected without wrapping the absolute range");
    const CaptureFrameMapping maxPast = mapCaptureRelativeFrameRange(0xFFFFFFFFu, 1, 1);
    check(!maxPast.ok && maxPast.error == CaptureFrameMapError::absolute_overflow,
          "origin max plus relative 1 overflows before count is added");
    const CaptureFrameMapping maxCount = mapCaptureRelativeFrameRange(0xFFFFFFFFu, 0, 2);
    check(!maxCount.ok && maxCount.error == CaptureFrameMapError::absolute_overflow,
          "origin max plus count 2 overflows by one frame");
    const CaptureFrameMapping huge = mapCaptureRelativeFrameRange(
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu);
    check(!huge.ok && huge.error == CaptureFrameMapError::absolute_overflow &&
              captureFrameMapErrorName(CaptureFrameMapError::none) == "none",
          "large relative/count sum is rejected in 64 bits without wrapping");
}

} // namespace

int main() {
    try {
        packsKnownLittleEndianLayout();
        preservesFiniteExtremesAndSilenceBitExactly();
        rejectsShapeCapacityAndOverlapWithoutWriting();
        acceptsAdjacentSpansButRejectsEveryOverlap();
        rejectsNonFiniteWithoutPartialWrite();
        mapsRelativeCaptureFramesIntoWavAbsoluteOriginRange();
    } catch (const std::exception& e) {
        std::cerr << "Failed: " << e.what() << '\n';
        return 1;
    }
    std::cout << "Multitrack capture seam packer passed (little-endian bit-exact, finite/silence, "
                 "shape/capacity/non-finite rejection with no partial write, adjacent spans legal, "
                 "all in-place/partial overlaps rejected untouched, 64-bit WAV origin mapping "
                 "with boundary overflow rejection).\n";
    return 0;
}
