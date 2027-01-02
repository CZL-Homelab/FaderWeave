// SPDX-License-Identifier: AGPL-3.0-only
// Device-free tests for the multitrack core writing real WAV files
// through DisposableWavSink into caller-created temporary directories.
// Synthetic PCM only: no devices, no user files, no production paths.
// The final two cases drive the complete same-clock path
// (SameClockStemAssembler -> MultiTrackStaging -> StagingWriterAdapter
// -> MultiTrackTakeCoordinator -> DisposableWavSink) with two distinct
// synthetic sources and a shared origin frame; they exercise test-only
// disposable files and make no production or format claim.
#include "audio/multitrack.hpp"
#include "audio/multitrack_assembler.hpp"
#include "audio/multitrack_writer.hpp"
#include "disposable_wav_sink.hpp"
#include "multitrack_capture_seam.hpp"
#include "multitrack_prepared_take.hpp"
#include "multitrack_take_readback.hpp"
#include "multitrack_wav_delivery.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool g_countAllocations = false;
std::size_t g_allocationCount = 0;
} // namespace

void* operator new(std::size_t size) {
    if (g_countAllocations) ++g_allocationCount;
    if (void* const block = std::malloc(size == 0 ? 1 : size)) return block;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* block) noexcept { std::free(block); }
void operator delete(void* block, std::size_t) noexcept { std::free(block); }
void operator delete[](void* block) noexcept { std::free(block); }
void operator delete[](void* block, std::size_t) noexcept { std::free(block); }

namespace {

using namespace fw;
using namespace fw::test;

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Failed: " << message << '\n';
        std::exit(1);
    }
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        // Unique even when an earlier failing run exited without cleanup.
        static int counter = 0;
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto stamp = std::filesystem::temp_directory_path() /
                           ("fw-multitrack-wav-" + std::to_string(ticks) + "-" +
                            std::to_string(++counter));
        std::filesystem::create_directories(stamp);
        path = stamp;
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

std::vector<std::uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "read back written wav file");
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                     std::istreambuf_iterator<char>());
}

std::uint32_t readU32LE(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::uint16_t readU16LE(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset]) |
           (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

void writeU16LE(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xff);
    bytes[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
}

void writeU32LE(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xff);
    bytes[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    bytes[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
    bytes[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
}

bool tagIs(const std::vector<std::uint8_t>& bytes, std::size_t offset, const char* tag) {
    return std::memcmp(bytes.data() + offset, tag, 4) == 0;
}

// Deterministic float32 sine for one channel.
std::vector<std::uint8_t> sinePayload(std::uint32_t startFrame, std::uint32_t count,
                                      double frequency, std::uint32_t sampleRate) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(static_cast<std::size_t>(count) * 4);
    for (std::uint32_t i = 0; i < count; ++i) {
        const float value = 0.5f * static_cast<float>(
            std::sin(2.0 * 3.14159265358979323846 * frequency * (startFrame + i) / sampleRate));
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        bytes.push_back(static_cast<std::uint8_t>(bits & 0xff));
        bytes.push_back(static_cast<std::uint8_t>((bits >> 8) & 0xff));
        bytes.push_back(static_cast<std::uint8_t>((bits >> 16) & 0xff));
        bytes.push_back(static_cast<std::uint8_t>((bits >> 24) & 0xff));
    }
    return bytes;
}

std::vector<MultiTrackFrame> framesOf(std::initializer_list<const std::vector<std::uint8_t>*> payloads) {
    std::vector<MultiTrackFrame> frames;
    for (const auto* payload : payloads) frames.push_back(MultiTrackFrame{*payload});
    return frames;
}

void verifyWavHeader(const std::vector<std::uint8_t>& bytes, std::uint32_t channels,
                     std::uint32_t sampleRate, std::uint32_t dataFrames) {
    check(bytes.size() == 44 + dataFrames * channels * 4, "wav file has header + dataFrames");
    check(tagIs(bytes, 0, "RIFF") && tagIs(bytes, 8, "WAVE"), "wav RIFF/WAVE tags");
    check(readU32LE(bytes, 4) == 36 + dataFrames * channels * 4, "wav RIFF size patched");
    check(tagIs(bytes, 12, "fmt ") && readU32LE(bytes, 16) == 16, "wav fmt chunk");
    check(readU16LE(bytes, 20) == 3, "wav format is IEEE float");
    check(readU16LE(bytes, 22) == channels, "wav channel count");
    check(readU32LE(bytes, 24) == sampleRate, "wav sample rate");
    check(readU32LE(bytes, 28) == sampleRate * channels * 4, "wav byte rate");
    check(readU16LE(bytes, 32) == channels * 4, "wav block align");
    check(readU16LE(bytes, 34) == 32, "wav bits per sample");
    check(tagIs(bytes, 36, "data"), "wav data tag");
    check(readU32LE(bytes, 40) == dataFrames * channels * 4, "wav data size patched");
}

// Parsed payload of an fwck clock-origin chunk.
struct FwckChunk {
    std::uint32_t originFrame;
    std::uint32_t sampleRate;
    std::uint32_t bytesPerFrame;
    std::uint32_t committedFrames;
};

FwckChunk parseFwckChunk(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    check(offset + 24 <= bytes.size(), "fwck: chunk fits in file");
    check(tagIs(bytes, offset, "fwck"), "fwck: tag");
    check(readU32LE(bytes, offset + 4) == 16, "fwck: payload size is 16");
    return {readU32LE(bytes, offset + 8), readU32LE(bytes, offset + 12),
            readU32LE(bytes, offset + 16), readU32LE(bytes, offset + 20)};
}

void verifyWavHeaderWithOrigin(const std::vector<std::uint8_t>& bytes, std::uint32_t channels,
                               std::uint32_t sampleRate, std::uint32_t dataFrames,
                               std::uint32_t originFrame) {
    const std::uint32_t dataBytes = dataFrames * channels * 4;
    check(bytes.size() == 44 + dataBytes + 24, "fwck: file has header + data + fwck chunk");
    check(tagIs(bytes, 0, "RIFF") && tagIs(bytes, 8, "WAVE"), "fwck: wav RIFF/WAVE tags");
    check(readU32LE(bytes, 4) == 36 + dataBytes + 24, "fwck: RIFF size includes fwck chunk");
    check(tagIs(bytes, 12, "fmt ") && readU32LE(bytes, 16) == 16, "fwck: wav fmt chunk");
    check(readU16LE(bytes, 20) == 3, "fwck: wav format is IEEE float");
    check(readU16LE(bytes, 22) == channels, "fwck: wav channel count");
    check(readU32LE(bytes, 24) == sampleRate, "fwck: wav sample rate");
    check(readU32LE(bytes, 28) == sampleRate * channels * 4, "fwck: wav byte rate");
    check(readU16LE(bytes, 32) == channels * 4, "fwck: wav block align");
    check(readU16LE(bytes, 34) == 32, "fwck: wav bits per sample");
    check(tagIs(bytes, 36, "data"), "fwck: wav data tag");
    check(readU32LE(bytes, 40) == dataBytes, "fwck: wav data size patched");
    const FwckChunk fwck = parseFwckChunk(bytes, 44 + dataBytes);
    check(fwck.originFrame == originFrame, "fwck: origin frame");
    check(fwck.sampleRate == sampleRate, "fwck: sample rate");
    check(fwck.bytesPerFrame == channels * 4, "fwck: bytes per frame");
    check(fwck.committedFrames == dataFrames, "fwck: committed frames");
}

namespace assembler_test {
namespace auth = fw::take_authorization;
namespace mt = fw::multitrack_take;
namespace st = fw::multitrack_staging;
namespace ma = fw::multitrack_assembler;
namespace mw = fw::multitrack_writer;

// Two clearly distinct synthetic sources (Programme 440 Hz, Host
// 550 Hz) written through the real same-clock assembler/staging/
// writer/coordinator path into disposable WAV sinks in one unique
// caller-created temporary directory. Both sinks receive the same
// declared origin frame through the existing DisposableWavSink
// metadata API before their first append.
struct WavTakeFixture {
    static constexpr std::uint32_t kBytesPerFrame = 4; // mono float32
    static constexpr std::uint32_t kSampleRate = 48000;
    static constexpr std::uint32_t kFramesPerBlock = 4;
    static constexpr std::uint32_t kOriginFrame = 480;
    static constexpr std::uint64_t kGeneration = 1;

    TempDir dir;
    DisposableWavSink programme;
    DisposableWavSink host;
    mt::MultiTrackTakeCoordinator take;
    st::MultiTrackStaging staging;
    std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    std::array<mt::SinkBinding, 2> bindings{};
    ma::ClockDomain domain{21, true};
    ma::SameClockStemAssembler assembler;
    mw::StagingWriterAdapter writer;
    auth::TakeTicket ticket{};

    explicit WavTakeFixture(std::string_view destination)
        : programme(dir.path, "programme.wav", 1, kSampleRate),
          host(dir.path, "host.wav", 1, kSampleRate),
          take(kBytesPerFrame),
          staging(4, 2, kBytesPerFrame, kFramesPerBlock),
          assembler(staging, take, kBytesPerFrame, kFramesPerBlock),
          writer(staging, take) {
        check(programme.ok() && host.ok(),
              "assembler-wav: both disposable wav sinks created in the temp dir");
        programme.setOriginFrame(kOriginFrame);
        host.setOriginFrame(kOriginFrame);
        bindings[0] = mt::SinkBinding{auth::TrackKind::Programme, &programme};
        bindings[1] = mt::SinkBinding{auth::TrackKind::Host, &host};
        check(take.arm(auth::ArmRequest{auth::TakeSource::LocalForeground, true, roster,
                                        std::string(destination), kGeneration})
                  .ok,
              "assembler-wav: arm reviewed programme+host take");
        check(take.bindSinks(bindings, destination, kGeneration).ok,
              "assembler-wav: bind both sinks in plan order");
        const auto [beginResult, ticketOpt] = take.begin(kGeneration);
        check(beginResult.ok && ticketOpt.has_value(), "assembler-wav: begin issues ticket");
        ticket = *ticketOpt;
        check(staging.start(kGeneration, ticket), "assembler-wav: staging starts on ticket");
        check(assembler.bind(kGeneration, ticket, domain, roster),
              "assembler-wav: assembler binds the exact coordinator plan");
        check(writer.bind(ticket), "assembler-wav: writer binds the same take");
    }
};

void checkOnlyExpectedWavFiles(const std::filesystem::path& dir) {
    std::size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        ++count;
        const std::string name = entry.path().filename().string();
        check(name == "programme.wav" || name == "host.wav",
              "assembler-wav: no stray file in the disposable temp dir");
    }
    check(count == 2, "assembler-wav: temp dir holds exactly the two expected wav files");
}

void checkDeliveryRejections(const std::vector<std::uint8_t>& programme,
                             const std::vector<std::uint8_t>& host, std::uint32_t origin,
                             std::uint32_t sampleRate, std::uint32_t bytesPerFrame,
                             std::uint32_t committedFrames) {
    const std::size_t dataBytes =
        static_cast<std::size_t>(committedFrames) * bytesPerFrame;
    const std::size_t fwck = 44 + dataBytes;
    check(programme.size() == fwck + 24 && host.size() == fwck + 24,
          "delivery-gate: expected header + data + fwck artifacts");
    check(readU32LE(host, fwck + 8) == origin,
          "delivery-gate: source artifact carries the declared origin");

    const auto expectFailure = [&](const std::vector<std::uint8_t>& bad,
                                   WavDeliveryError expected, const char* message) {
        const std::vector<std::uint8_t> snapshot = bad;
        const std::array<std::span<const std::uint8_t>, 2> tracks{
            std::span<const std::uint8_t>(programme), std::span<const std::uint8_t>(bad)};
        const WavDeliveryResult result = validateWavDelivery(tracks);
        check(!result.ok && result.error == expected && result.trackIndex == 1, message);
        check(wavDeliveryErrorName(result.error) != "none",
              "delivery-gate: failure reason has a printable name");
        check(bad == snapshot, "delivery-gate: rejected artifact is not repaired or written");
    };

    auto differentOrigin = host;
    differentOrigin[fwck + 8] ^= 1;
    expectFailure(differentOrigin, WavDeliveryError::origin_mismatch,
                  "delivery-gate: different fwck origin is rejected");

    auto differentRate = host;
    const std::uint32_t otherRate = sampleRate + 1;
    writeU32LE(differentRate, 24, otherRate);
    writeU32LE(differentRate, 28, otherRate * bytesPerFrame);
    writeU32LE(differentRate, fwck + 12, otherRate);
    expectFailure(differentRate, WavDeliveryError::rate_mismatch,
                  "delivery-gate: different sample rate is rejected");

    auto differentBpf = host;
    writeU16LE(differentBpf, 22, 2);
    writeU32LE(differentBpf, 28, sampleRate * 8);
    writeU16LE(differentBpf, 32, 8);
    writeU32LE(differentBpf, fwck + 16, 8);
    writeU32LE(differentBpf, fwck + 20, static_cast<std::uint32_t>(dataBytes / 8));
    expectFailure(differentBpf, WavDeliveryError::bytes_per_frame_mismatch,
                  "delivery-gate: different bytesPerFrame is rejected");

    const std::size_t shortDataBytes = dataBytes / 2;
    std::vector<std::uint8_t> differentFrames;
    differentFrames.reserve(44 + shortDataBytes + 24);
    differentFrames.insert(differentFrames.end(), host.begin(), host.begin() + 44);
    differentFrames.insert(differentFrames.end(), host.begin() + 44,
                           host.begin() + 44 + shortDataBytes);
    differentFrames.insert(differentFrames.end(), host.begin() + fwck, host.end());
    writeU32LE(differentFrames, 4, static_cast<std::uint32_t>(36 + shortDataBytes + 24));
    writeU32LE(differentFrames, 40, static_cast<std::uint32_t>(shortDataBytes));
    writeU32LE(differentFrames, 44 + shortDataBytes + 20, committedFrames / 2);
    expectFailure(differentFrames, WavDeliveryError::committed_frames_mismatch,
                  "delivery-gate: different committedFrames is rejected");

    auto missingFwck = host;
    missingFwck.resize(44 + dataBytes);
    writeU32LE(missingFwck, 4, static_cast<std::uint32_t>(36 + dataBytes));
    expectFailure(missingFwck, WavDeliveryError::fwck_missing,
                  "delivery-gate: missing fwck is rejected");

    auto truncated = host;
    truncated.pop_back();
    expectFailure(truncated, WavDeliveryError::truncated,
                  "delivery-gate: truncated file is rejected");

    auto badFwckSize = host;
    writeU32LE(badFwckSize, fwck + 4, 20);
    expectFailure(badFwckSize, WavDeliveryError::fwck_size,
                  "delivery-gate: illegal fwck chunk length is rejected");

    auto badDataSize = host;
    writeU32LE(badDataSize, 40, static_cast<std::uint32_t>(dataBytes + 1));
    expectFailure(badDataSize, WavDeliveryError::data_size,
                  "delivery-gate: illegal data chunk length is rejected");

    const std::array<std::span<const std::uint8_t>, 1> single{
        std::span<const std::uint8_t>(programme)};
    const WavDeliveryResult tooFew = validateWavDelivery(single);
    check(!tooFew.ok && tooFew.error == WavDeliveryError::too_few_tracks,
          "delivery-gate: a single track is not a common delivery result");
}

void checkOrderedDeliveryGate(const std::vector<std::uint8_t>& programme,
                              const std::vector<std::uint8_t>& host, std::uint32_t origin,
                              std::uint32_t sampleRate, std::uint32_t bytesPerFrame,
                              std::uint32_t committedFrames) {
    using auth::TrackKind;
    constexpr WavArtifactIdentity programmeId{101};
    constexpr WavArtifactIdentity hostId{202};
    const std::array<TrackKind, 2> expected{TrackKind::Programme, TrackKind::Host};
    const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
        return std::span<const std::uint8_t>(bytes);
    };
    const std::array<WavDeliveryArtifact, 2> delivered{{
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
        WavDeliveryArtifact{TrackKind::Host, hostId, spanOf(host)},
    }};

    const WavDeliveryResult accepted = validateWavDeliveryRoster(expected, delivered);
    check(accepted.ok && accepted.error == WavDeliveryError::none &&
              accepted.info.originFrame == origin &&
              accepted.info.sampleRate == sampleRate &&
              accepted.info.bytesPerFrame == bytesPerFrame &&
              accepted.info.committedFrames == committedFrames,
          "delivery-gate: ordered roster accepts the two actual distinct artifacts");

    // The legacy gate keeps its old consistency-only contract and does
    // not claim to know artifact roles or identity.
    const std::array<std::span<const std::uint8_t>, 2> repeatedSpan{
        spanOf(programme), spanOf(programme)};
    check(validateWavDelivery(repeatedSpan).ok,
          "delivery-gate: legacy gate stays metadata consistency only");
    const std::array<std::span<const std::uint8_t>, 2> reversedSpans{
        spanOf(host), spanOf(programme)};
    check(validateWavDelivery(reversedSpans).ok,
          "delivery-gate: legacy gate makes no ordered-role claim");

    const auto expectFailure = [&](std::span<const TrackKind> roster,
                                   std::span<const WavDeliveryArtifact> artifacts,
                                   WavDeliveryError expectedError, std::size_t index,
                                   const char* message) {
        const std::vector<std::uint8_t> programmeSnapshot = programme;
        const std::vector<std::uint8_t> hostSnapshot = host;
        const WavDeliveryResult result = validateWavDeliveryRoster(roster, artifacts);
        check(!result.ok && result.error == expectedError && result.trackIndex == index,
              message);
        check(wavDeliveryErrorName(result.error) != "none",
              "delivery-gate: ordered failure reason has a printable name");
        check(programme == programmeSnapshot && host == hostSnapshot,
              "delivery-gate: ordered gate leaves caller bytes untouched");
    };

    const std::array<WavDeliveryArtifact, 2> repeatedActual{{
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
        WavDeliveryArtifact{TrackKind::Host, hostId, spanOf(programme)},
    }};
    expectFailure(expected, repeatedActual, WavDeliveryError::artifact_alias, 1,
                  "delivery-gate: same actual artifact in both roles is rejected");

    const auto overlapping =
        std::span<const std::uint8_t>(programme.data() + 4, programme.size() - 4);
    const std::array<WavDeliveryArtifact, 2> aliased{{
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
        WavDeliveryArtifact{TrackKind::Host, hostId, overlapping},
    }};
    expectFailure(expected, aliased, WavDeliveryError::artifact_alias, 1,
                  "delivery-gate: overlapping span alias is rejected");

    const std::array<WavDeliveryArtifact, 2> reversed{{
        WavDeliveryArtifact{TrackKind::Host, hostId, spanOf(host)},
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
    }};
    expectFailure(expected, reversed, WavDeliveryError::artifact_order_mismatch, 0,
                  "delivery-gate: reversed Programme/Host delivery is rejected");
    const std::array<TrackKind, 2> reversedExpected{TrackKind::Host, TrackKind::Programme};
    expectFailure(reversedExpected, delivered, WavDeliveryError::artifact_order_mismatch, 0,
                  "delivery-gate: delivery must match the ordered expected roster");

    const std::array<TrackKind, 2> duplicateExpected{TrackKind::Programme,
                                                     TrackKind::Programme};
    expectFailure(duplicateExpected, delivered, WavDeliveryError::roster_duplicate_role, 1,
                  "delivery-gate: duplicate expected role is rejected");
    const std::array<WavDeliveryArtifact, 2> duplicateRole{{
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
        WavDeliveryArtifact{TrackKind::Programme, hostId, spanOf(host)},
    }};
    expectFailure(expected, duplicateRole, WavDeliveryError::artifact_duplicate_role, 1,
                  "delivery-gate: duplicate delivered role is rejected");

    const std::array<TrackKind, 2> unknownExpected{TrackKind::Programme,
                                                   static_cast<TrackKind>(99)};
    expectFailure(unknownExpected, delivered, WavDeliveryError::roster_unknown_role, 1,
                  "delivery-gate: unknown expected role is rejected");
    const std::array<WavDeliveryArtifact, 2> unknownArtifact{{
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
        WavDeliveryArtifact{static_cast<TrackKind>(99), hostId, spanOf(host)},
    }};
    expectFailure(expected, unknownArtifact, WavDeliveryError::artifact_unknown_role, 1,
                  "delivery-gate: unknown delivered role is rejected");

    const std::array<TrackKind, 3> threeExpected{TrackKind::Programme, TrackKind::Host,
                                                 TrackKind::Guest};
    expectFailure(threeExpected, delivered, WavDeliveryError::artifact_count_mismatch, 2,
                  "delivery-gate: fewer artifacts than expected roles is rejected");
    const std::array<WavDeliveryArtifact, 1> oneArtifact{{delivered[0]}};
    expectFailure(expected, oneArtifact, WavDeliveryError::artifact_count_mismatch, 1,
                  "delivery-gate: fewer delivered artifacts than expected roles is rejected");
    const std::array<WavDeliveryArtifact, 3> extraArtifact{
        {delivered[0], delivered[1], delivered[0]}};
    expectFailure(expected, extraArtifact, WavDeliveryError::artifact_count_mismatch, 2,
                  "delivery-gate: extra delivered artifact is rejected");

    const std::array<WavDeliveryArtifact, 2> missingIdentity{{
        WavDeliveryArtifact{TrackKind::Programme, WavArtifactIdentity{0},
                            spanOf(programme)},
        WavDeliveryArtifact{TrackKind::Host, hostId, spanOf(host)},
    }};
    expectFailure(expected, missingIdentity, WavDeliveryError::artifact_identity_missing, 0,
                  "delivery-gate: unissued zero artifact identity is rejected");

    // Distinct spans at different addresses can still be copies of one
    // artifact; the duplicate opaque token catches that even though the
    // memory ranges do not overlap.
    const std::vector<std::uint8_t> hostCopy = host;
    const std::array<WavDeliveryArtifact, 2> duplicateIdentity{{
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
        WavDeliveryArtifact{TrackKind::Host, programmeId, spanOf(hostCopy)},
    }};
    expectFailure(expected, duplicateIdentity, WavDeliveryError::artifact_identity_duplicate,
                  1, "delivery-gate: duplicate caller artifact identity is rejected");

    const std::size_t fwck =
        44 + static_cast<std::size_t>(committedFrames) * bytesPerFrame;
    auto differentOrigin = host;
    differentOrigin[fwck + 8] ^= 1;
    const std::array<WavDeliveryArtifact, 2> metadataMismatch{{
        WavDeliveryArtifact{TrackKind::Programme, programmeId, spanOf(programme)},
        WavDeliveryArtifact{TrackKind::Host, hostId, spanOf(differentOrigin)},
    }};
    expectFailure(expected, metadataMismatch, WavDeliveryError::origin_mismatch, 1,
                  "delivery-gate: ordered gate still enforces shared metadata");

    // Two independent artifacts with byte-identical silent samples are
    // valid: content equality is not identity, while the tokens differ
    // and the spans do not overlap.
    std::vector<std::uint8_t> silentA = programme;
    std::fill(silentA.begin() + 44, silentA.begin() + static_cast<std::ptrdiff_t>(fwck), 0);
    const std::vector<std::uint8_t> silentB = silentA;
    check(silentA == silentB && silentA.data() != silentB.data(),
          "delivery-gate: silent fixtures are identical but independently allocated");
    const std::array<WavDeliveryArtifact, 2> silentDelivered{{
        WavDeliveryArtifact{TrackKind::Programme, WavArtifactIdentity{303}, spanOf(silentA)},
        WavDeliveryArtifact{TrackKind::Host, WavArtifactIdentity{404}, spanOf(silentB)},
    }};
    const WavDeliveryResult silentResult =
        validateWavDeliveryRoster(expected, silentDelivered);
    check(silentResult.ok && silentResult.error == WavDeliveryError::none &&
              silentResult.info.originFrame == origin,
          "delivery-gate: equal silent data from independent identities is accepted");
}

// Rebuild a tiny valid fixture with a different committed frame count
// and fwck origin, copying only synthetic bytes already produced by the
// disposable sink. Handy for boundary checks without creating files.
std::vector<std::uint8_t> rewriteWavFrames(const std::vector<std::uint8_t>& source,
                                           std::uint32_t frames, std::uint32_t origin) {
    check(source.size() >= 44 + 24, "range-fixture: source has header + fwck");
    const std::size_t sourceFwck = source.size() - 24;
    const std::uint32_t sourceDataBytes = readU32LE(source, 40);
    check(sourceFwck == 44 + sourceDataBytes && sourceDataBytes != 0,
          "range-fixture: source has a non-empty data payload");
    const std::uint32_t bytesPerFrame = readU16LE(source, 32);
    const std::size_t dataBytes = static_cast<std::size_t>(frames) * bytesPerFrame;
    check(dataBytes <= static_cast<std::size_t>(UINT32_MAX - 36 - 24),
          "range-fixture: requested data fits RIFF");
    std::vector<std::uint8_t> out(44 + dataBytes + 24, 0);
    std::copy(source.begin(), source.begin() + 44, out.begin());
    for (std::size_t i = 0; i < dataBytes; ++i)
        out[44 + i] = source[44 + (i % sourceDataBytes)];
    const std::size_t fwck = 44 + dataBytes;
    std::copy(source.begin() + static_cast<std::ptrdiff_t>(sourceFwck), source.end(),
              out.begin() + static_cast<std::ptrdiff_t>(fwck));
    writeU32LE(out, 4, static_cast<std::uint32_t>(36 + dataBytes + 24));
    writeU32LE(out, 40, static_cast<std::uint32_t>(dataBytes));
    writeU32LE(out, fwck + 8, origin);
    writeU32LE(out, fwck + 20, frames);
    return out;
}

void checkBoundedMetadataRange(const std::vector<std::uint8_t>& source,
                               std::uint32_t origin) {
    const auto expectAccepted = [](const std::vector<std::uint8_t>& bytes,
                                   std::uint32_t frames, std::uint32_t expectedOrigin,
                                   std::uint64_t expectedEnd, const char* message) {
        const std::array<std::span<const std::uint8_t>, 2> tracks{
            std::span<const std::uint8_t>(bytes), std::span<const std::uint8_t>(bytes)};
        const WavDeliveryResult result = validateWavDelivery(tracks);
        check(result.ok && result.error == WavDeliveryError::none &&
                  result.info.originFrame == expectedOrigin &&
                  result.info.committedFrames == frames &&
                  result.info.metadataRangeStart == expectedOrigin &&
                  result.info.metadataRangeEnd == expectedEnd,
              message);
    };
    const auto expectFailure = [](const std::vector<std::uint8_t>& bytes,
                                  WavDeliveryError expected, const char* message) {
        const std::vector<std::uint8_t> snapshot = bytes;
        const std::array<std::span<const std::uint8_t>, 2> tracks{
            std::span<const std::uint8_t>(bytes), std::span<const std::uint8_t>(bytes)};
        const WavDeliveryResult result = validateWavDelivery(tracks);
        check(!result.ok && result.error == expected &&
                  wavDeliveryErrorName(result.error) != "none" && bytes == snapshot,
              message);
    };

    const std::uint32_t maxTake = auth::kMaxTakeFrames;
    expectAccepted(source, 8, origin, static_cast<std::uint64_t>(origin) + 8,
                   "metadata-range: normal fixture range is origin + committed");
    const std::vector<std::uint8_t> zeroPrefix = rewriteWavFrames(source, 0, origin);
    expectAccepted(zeroPrefix, 0, origin, origin,
                   "metadata-range: zero-frame prefix is a valid empty metadata interval");
    const std::vector<std::uint8_t> shortPrefix = rewriteWavFrames(source, 4, origin);
    expectAccepted(shortPrefix, 4, origin, static_cast<std::uint64_t>(origin) + 4,
                   "metadata-range: short recovered prefix stays valid metadata");

    const std::vector<std::uint8_t> nearMax = rewriteWavFrames(source, 4, 0xFFFFFFFCu);
    expectAccepted(nearMax, 4, 0xFFFFFFFCu, std::uint64_t{0x100000000ULL},
                   "metadata-range: near-max origin uses a 64-bit exclusive end");
    const std::vector<std::uint8_t> maxIndex = rewriteWavFrames(source, 1, 0xFFFFFFFFu);
    expectAccepted(maxIndex, 1, 0xFFFFFFFFu, std::uint64_t{0x100000000ULL},
                   "metadata-range: last uint32 frame index fits one frame");
    const std::vector<std::uint8_t> overflow = rewriteWavFrames(source, 2, 0xFFFFFFFFu);
    expectFailure(overflow, WavDeliveryError::absolute_interval_overflow,
                  "metadata-range: interval past the uint32 frame space is rejected");

    const std::vector<std::uint8_t> maxCommitted = rewriteWavFrames(source, maxTake, origin);
    expectAccepted(maxCommitted, maxTake,
                   origin, static_cast<std::uint64_t>(origin) + maxTake,
                   "metadata-range: committed at kMaxTakeFrames is accepted");
    const std::vector<std::uint8_t> tooMany =
        rewriteWavFrames(source, maxTake + 1, origin);
    expectFailure(tooMany, WavDeliveryError::committed_out_of_range,
                  "metadata-range: committed past kMaxTakeFrames is rejected");
}

void checkSampleIntegrity(const std::vector<std::uint8_t>& programme,
                          const std::vector<std::uint8_t>& host) {
    const auto checkTwo = [](const std::vector<std::uint8_t>& a,
                             const std::vector<std::uint8_t>& b) {
        const std::array<std::span<const std::uint8_t>, 2> tracks{
            std::span<const std::uint8_t>(a), std::span<const std::uint8_t>(b)};
        return validateWavSampleIntegrity(tracks);
    };
    const auto withSample = [](const std::vector<std::uint8_t>& source,
                               std::uint32_t frame, std::uint32_t bits) {
        std::vector<std::uint8_t> copy = source;
        writeU32LE(copy, 44 + static_cast<std::size_t>(frame) * 4, bits);
        return copy;
    };

    const WavSampleResult normal = checkTwo(programme, host);
    check(normal.ok && normal.error == WavSampleError::none &&
              normal.delivery.ok && normal.scannedTracks == 2 &&
              normal.scannedFrames == 16 && normal.scannedSamples == 16,
          "sample-gate: real finite fixture passes the optional scan");

    const auto nanHost = withSample(host, 3, 0x7FC00000u);
    const WavSampleResult nanResult = checkTwo(programme, nanHost);
    check(!nanResult.ok && nanResult.error == WavSampleError::nan &&
              nanResult.trackIndex == 1 && nanResult.sampleIndex == 3 &&
              nanResult.frameIndex == 3 && nanResult.channelIndex == 0 &&
              wavSampleErrorName(nanResult.error) == "nan",
          "sample-gate: quiet NaN identifies the exact track and sample");
    const std::array<std::span<const std::uint8_t>, 2> metadataOnly{
        std::span<const std::uint8_t>(programme),
        std::span<const std::uint8_t>(nanHost)};
    check(validateWavDelivery(metadataOnly).ok,
          "sample-gate: O(1) metadata path stays independent of payload NaN");

    const auto infProgramme = withSample(programme, 1, 0x7F800000u);
    const WavSampleResult infResult = checkTwo(infProgramme, host);
    check(!infResult.ok && infResult.error == WavSampleError::infinity &&
              infResult.trackIndex == 0 && infResult.sampleIndex == 1,
          "sample-gate: positive infinity is a distinct failure");

    const auto negInfHost = withSample(host, 7, 0xFF800000u);
    const WavSampleResult negInfResult = checkTwo(programme, negInfHost);
    check(!negInfResult.ok && negInfResult.error == WavSampleError::infinity &&
              negInfResult.trackIndex == 1 && negInfResult.sampleIndex == 7,
          "sample-gate: negative infinity is caught on the last frame");

    const auto snanHost = withSample(host, 2, 0x7F800001u);
    const WavSampleResult snanResult = checkTwo(programme, snanHost);
    check(!snanResult.ok && snanResult.error == WavSampleError::invalid_float32_format &&
              snanResult.trackIndex == 1 && snanResult.sampleIndex == 2 &&
              wavSampleErrorName(snanResult.error) == "invalid_float32_format",
          "sample-gate: signaling-NaN invalid float32 format is distinct");

    // Finite extremes, subnormals and both signed zeros are valid data.
    constexpr std::array<std::uint32_t, 8> kFiniteExtremes{
        0x7F7FFFFFu, 0xFF7FFFFFu, 0x00000001u, 0x80000001u,
        0x00000000u, 0x80000000u, 0x00800000u, 0x807FFFFFu};
    std::vector<std::uint8_t> extremesA = programme;
    std::vector<std::uint8_t> extremesB = host;
    for (std::size_t i = 0; i < kFiniteExtremes.size(); ++i) {
        writeU32LE(extremesA, 44 + i * 4, kFiniteExtremes[i]);
        writeU32LE(extremesB, 44 + i * 4, kFiniteExtremes[i]);
    }
    const WavSampleResult extremesResult = checkTwo(extremesA, extremesB);
    check(extremesResult.ok && extremesResult.error == WavSampleError::none,
          "sample-gate: finite extremes, subnormals and signed zeros are accepted");

    std::vector<std::uint8_t> silentA = programme;
    std::vector<std::uint8_t> silentB = host;
    std::fill(silentA.begin() + 44, silentA.begin() + 44 + 32, 0);
    std::fill(silentB.begin() + 44, silentB.begin() + 44 + 32, 0);
    const WavSampleResult silentResult = checkTwo(silentA, silentB);
    check(silentResult.ok && silentResult.error == WavSampleError::none,
          "sample-gate: legal zero silence is not misjudged");

    const std::array<std::span<const std::uint8_t>, 1> oneTrack{
        std::span<const std::uint8_t>(programme)};
    const WavSampleResult one = validateWavSampleIntegrity(oneTrack);
    check(!one.ok && one.error == WavSampleError::metadata_invalid &&
              one.delivery.error == WavDeliveryError::too_few_tracks,
          "sample-gate: track lower bound rejects before scanning");
    const std::array<std::span<const std::uint8_t>, 4> fourTracks{
        std::span<const std::uint8_t>(programme), std::span<const std::uint8_t>(host),
        std::span<const std::uint8_t>(programme), std::span<const std::uint8_t>(host)};
    const WavSampleResult four = validateWavSampleIntegrity(fourTracks);
    check(!four.ok && four.error == WavSampleError::metadata_invalid &&
              four.delivery.error == WavDeliveryError::too_many_tracks,
          "sample-gate: track upper bound rejects before scanning");

    const auto maxFrames = rewriteWavFrames(programme, auth::kMaxTakeFrames, 480);
    const auto maxFramesHost = rewriteWavFrames(host, auth::kMaxTakeFrames, 480);
    const WavSampleResult maxScan = checkTwo(maxFrames, maxFramesHost);
    check(maxScan.ok && maxScan.error == WavSampleError::none &&
              maxScan.scannedTracks == 2 &&
              maxScan.scannedFrames == 2ULL * auth::kMaxTakeFrames &&
              maxScan.scannedSamples == 2ULL * auth::kMaxTakeFrames,
          "sample-gate: scan accepts exactly kMaxTakeFrames per track");

    auto tooManyFrames = rewriteWavFrames(host, auth::kMaxTakeFrames + 1, 480);
    writeU32LE(tooManyFrames, 44, 0x7FC00000u); // NaN would fail if scanned.
    const std::array<std::span<const std::uint8_t>, 2> overBound{
        std::span<const std::uint8_t>(tooManyFrames),
        std::span<const std::uint8_t>(tooManyFrames)};
    const WavSampleResult overResult = validateWavSampleIntegrity(overBound);
    check(!overResult.ok && overResult.error == WavSampleError::metadata_invalid &&
              overResult.delivery.error == WavDeliveryError::committed_out_of_range,
          "sample-gate: past kMaxTakeFrames fails metadata before any scan");
}

TakeReadbackResult validateTakeArtifacts(const mt::CoordinatorStatus& status,
                                         const std::vector<std::uint8_t>& programme,
                                         const std::vector<std::uint8_t>& host,
                                         std::uint64_t firstIdentity = 501) {
    const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
        return std::span<const std::uint8_t>(bytes);
    };
    const std::array<auth::TrackKind, 2> expected{auth::TrackKind::Programme,
                                                   auth::TrackKind::Host};
    const std::array<WavDeliveryArtifact, 2> delivered{{
        WavDeliveryArtifact{auth::TrackKind::Programme,
                            WavArtifactIdentity{firstIdentity}, spanOf(programme)},
        WavDeliveryArtifact{auth::TrackKind::Host,
                            WavArtifactIdentity{firstIdentity + 1}, spanOf(host)},
    }};
    return validateTakeReadback(status, expected, delivered);
}

class FailOnAppendSink final : public MultiTrackSink {
public:
    explicit FailOnAppendSink(DisposableWavSink& sink) : sink_(&sink) {}
    std::size_t failOnCall = 0;
    std::size_t calls = 0;
    bool append(std::span<const std::uint8_t> bytes,
                std::uint32_t firstFrame) noexcept override {
        ++calls;
        if (failOnCall != 0 && calls == failOnCall) return false;
        return sink_->append(bytes, firstFrame);
    }
    bool seal(std::uint32_t committed) noexcept override {
        return sink_->seal(committed);
    }

private:
    DisposableWavSink* sink_;
};

// Stereo 3-track fixture fed through the new capture seam producer
// (strict little-endian pack + whole-batch validation -> existing
// assembler -> staging/writer/coordinator) into disposable WAV files.
using CaptureSeamProducer = fw::test::SameClockSyntheticBlockProducer;

struct CaptureSeamWavFixture {
    static constexpr std::uint32_t kBytesPerFrame = 8; // stereo float32
    static constexpr std::uint32_t kSampleRate = 48000;
    static constexpr std::uint32_t kFramesPerBlock = 4;
    static constexpr std::uint32_t kOriginFrame = 480;
    static constexpr std::uint64_t kGeneration = 1;

    TempDir dir;
    DisposableWavSink programme;
    DisposableWavSink host;
    DisposableWavSink guest;
    mt::MultiTrackTakeCoordinator take;
    st::MultiTrackStaging staging;
    std::array<auth::TakeTrack, 3> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Guest)};
    std::array<mt::SinkBinding, 3> bindings{};
    ma::ClockDomain domain{31, true};
    ma::SameClockStemAssembler assembler;
    CaptureSeamProducer producer;
    mw::StagingWriterAdapter writer;
    auth::TakeTicket ticket{};

    explicit CaptureSeamWavFixture(std::string_view destination)
        : programme(dir.path, "programme.wav", 2, kSampleRate),
          host(dir.path, "host.wav", 2, kSampleRate),
          guest(dir.path, "guest.wav", 2, kSampleRate),
          take(kBytesPerFrame),
          staging(4, 3, kBytesPerFrame, kFramesPerBlock),
          assembler(staging, take, kBytesPerFrame, kFramesPerBlock),
          producer(assembler),
          writer(staging, take) {
        check(programme.ok() && host.ok() && guest.ok(),
              "capture-seam-wav: three disposable stereo wav sinks created");
        programme.setOriginFrame(kOriginFrame);
        host.setOriginFrame(kOriginFrame);
        guest.setOriginFrame(kOriginFrame);
        bindings[0] = mt::SinkBinding{auth::TrackKind::Programme, &programme};
        bindings[1] = mt::SinkBinding{auth::TrackKind::Host, &host};
        bindings[2] = mt::SinkBinding{auth::TrackKind::Guest, &guest};
        check(take.arm(auth::ArmRequest{auth::TakeSource::LocalForeground, true, roster,
                                        std::string(destination), kGeneration})
                  .ok,
              "capture-seam-wav: reviewed three-track take arms");
        check(take.bindSinks(bindings, destination, kGeneration).ok,
              "capture-seam-wav: three sinks bind in plan order");
        const auto [beginResult, ticketOpt] = take.begin(kGeneration);
        check(beginResult.ok && ticketOpt.has_value(),
              "capture-seam-wav: begin issues ticket");
        ticket = *ticketOpt;
        check(staging.start(kGeneration, ticket), "capture-seam-wav: staging starts");
        check(producer.bind(kGeneration, ticket, domain, roster),
              "capture-seam-wav: capture producer binds exact plan");
        check(writer.bind(ticket), "capture-seam-wav: writer binds same take");
    }
};

std::array<Frame, CaptureSeamWavFixture::kFramesPerBlock> captureFrames(
    auth::TrackKind kind, std::uint32_t firstFrame) {
    std::array<Frame, CaptureSeamWavFixture::kFramesPerBlock> out{};
    const float base = kind == auth::TrackKind::Programme
                           ? 0.21f
                           : (kind == auth::TrackKind::Host ? -0.34f : 0.47f);
    for (std::uint32_t i = 0; i < out.size(); ++i) {
        const float t = static_cast<float>(firstFrame + i);
        out[i] = Frame{base + 0.013f * t, -base * 0.5f - 0.007f * t};
    }
    return out;
}

using CaptureFrames = std::array<Frame, CaptureSeamWavFixture::kFramesPerBlock>;
using CaptureBlocks = std::array<fw::test::CaptureTrackBlock, 3>;

CaptureBlocks captureBatchOf(const CaptureFrames& programme, const CaptureFrames& host,
                             const CaptureFrames& guest) {
    return CaptureBlocks{{
        fw::test::CaptureTrackBlock{auth::TrackKind::Programme, programme},
        fw::test::CaptureTrackBlock{auth::TrackKind::Host, host},
        fw::test::CaptureTrackBlock{auth::TrackKind::Guest, guest}}};
}

std::vector<std::uint8_t> capturePacked(const CaptureFrames& frames) {
    std::vector<std::uint8_t> bytes(frames.size() * CaptureSeamWavFixture::kBytesPerFrame);
    const auto packed = packStereoFloat32LE(frames, bytes);
    check(packed.ok && packed.packedBytes == bytes.size(),
          "capture-seam-wav: expected frame pack succeeds");
    return bytes;
}

std::vector<std::uint8_t> concatBytes(const std::vector<std::uint8_t>& first,
                                      const std::vector<std::uint8_t>& second) {
    std::vector<std::uint8_t> out(first);
    out.insert(out.end(), second.begin(), second.end());
    return out;
}

void checkOnlyExpectedCaptureWavFiles(const std::filesystem::path& dir) {
    std::size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        ++count;
        const std::string name = entry.path().filename().string();
        check(name == "programme.wav" || name == "host.wav" || name == "guest.wav",
              "capture-seam-wav: no stray file in the disposable temp dir");
    }
    check(count == 3, "capture-seam-wav: temp dir holds exactly the three expected wav files");
}

} // namespace assembler_test

void assemblerWriterDisposableWavEndToEnd() {
    using namespace assembler_test;
    WavTakeFixture f("assembler-wav-end-to-end");

    const auto p0 = sinePayload(0, f.kFramesPerBlock, 440.0, f.kSampleRate);
    const auto h0 = sinePayload(0, f.kFramesPerBlock, 550.0, f.kSampleRate);
    const auto p1 = sinePayload(4, f.kFramesPerBlock, 440.0, f.kSampleRate);
    const auto h1 = sinePayload(4, f.kFramesPerBlock, 550.0, f.kSampleRate);

    // Host arrives before Programme for the first interval; the
    // assembler must commit once in plan order on the same domain.
    const ma::AssemblerResult h0First =
        f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Host, h0, 0, f.kFramesPerBlock);
    check(h0First.ok && !h0First.committed && h0First.error == ma::AssemblerError::none,
          "assembler-wav: Host stored first, interval still incomplete");
    const ma::AssemblerResult p0Done =
        f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Programme, p0, 0,
                           f.kFramesPerBlock);
    check(p0Done.ok && p0Done.committed, "assembler-wav: Programme completes interval 0 once");
    const mw::WriterResult pumped0 = f.writer.pumpOnce();
    check(pumped0.ok && pumped0.hadBlock, "assembler-wav: writer pushes interval 0");
    check(f.programme.writtenFrames() == f.kFramesPerBlock &&
              f.host.writtenFrames() == f.kFramesPerBlock,
          "assembler-wav: both sinks wrote the first complete interval");

    check(f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Programme, p1, 4,
                             f.kFramesPerBlock)
                  .ok,
          "assembler-wav: interval 1 Programme stored");
    const ma::AssemblerResult p1Done =
        f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Host, h1, 4, f.kFramesPerBlock);
    check(p1Done.ok && p1Done.committed, "assembler-wav: interval 1 commits");

    // A pending partial interval after the last complete block must be
    // discarded by stop() and never reach the WAV files.
    const auto p2 = sinePayload(8, f.kFramesPerBlock, 440.0, f.kSampleRate);
    const ma::AssemblerResult pendingPartial =
        f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Programme, p2, 8,
                           f.kFramesPerBlock);
    check(pendingPartial.ok && !pendingPartial.committed &&
              f.assembler.status().presentTracks == 1,
          "assembler-wav: partial interval stays pending, not staged");
    const ma::AssemblerResult stopped = f.assembler.stop();
    check(stopped.ok && !stopped.committed, "assembler-wav: stop discards partial and acks drain");
    check(f.staging.status().phase == st::StagingPhase::draining &&
              f.staging.status().producerQuiesced && f.staging.status().pending == 1,
          "assembler-wav: only the completed second interval remains staged");

    const mw::WriterResult drained = f.writer.drainAndFinish();
    check(drained.ok && f.writer.phase() == mw::WriterPhase::finished,
          "assembler-wav: writer drains interval 1 and finishes");
    const mt::CoordinatorStatus status = f.take.status();
    check(status.phase == mt::CoordinatorPhase::complete && status.error == mt::CoordinatorError::none &&
              status.acceptedFrames == 8 && status.committedFrames == 8 &&
              status.multi.has_value() && status.multi->phase == MultiTrackPhase::complete &&
              status.multi->accepted == 8 && status.multi->committed == 8 && status.multi->recovered,
          "assembler-wav: coordinator completes on the 8-frame common prefix");
    const st::StagingStatus stagingStatus = f.staging.status();
    check(stagingStatus.phase == st::StagingPhase::closed && stagingStatus.pending == 0 &&
              stagingStatus.enqueued == 2 && stagingStatus.nextFrame == 8 &&
              !stagingStatus.overflowed,
          "assembler-wav: staging closed cleanly after exactly two full intervals");

    const auto programmeFile = readFile(f.programme.path());
    const auto hostFile = readFile(f.host.path());
    verifyWavHeaderWithOrigin(programmeFile, 1, f.kSampleRate, 8, f.kOriginFrame);
    verifyWavHeaderWithOrigin(hostFile, 1, f.kSampleRate, 8, f.kOriginFrame);
    std::vector<std::uint8_t> expectedProgramme(p0);
    expectedProgramme.insert(expectedProgramme.end(), p1.begin(), p1.end());
    std::vector<std::uint8_t> expectedHost(h0);
    expectedHost.insert(expectedHost.end(), h1.begin(), h1.end());
    check(expectedProgramme != expectedHost &&
              std::vector<std::uint8_t>(programmeFile.begin() + 44,
                                        programmeFile.begin() + 44 +
                                            static_cast<std::ptrdiff_t>(expectedProgramme.size())) ==
                  expectedProgramme,
          "assembler-wav: programme file carries its own exact synthetic samples");
    check(std::vector<std::uint8_t>(hostFile.begin() + 44,
                                    hostFile.begin() + 44 +
                                        static_cast<std::ptrdiff_t>(expectedHost.size())) ==
              expectedHost,
          "assembler-wav: host file carries its own distinct synthetic samples");
    check(std::memcmp(programmeFile.data() + 44, hostFile.data() + 44, expectedProgramme.size()) !=
              0,
          "assembler-wav: two sources remain visibly distinct in the wav data");

    const std::array<std::span<const std::uint8_t>, 2> delivered{
        std::span<const std::uint8_t>(programmeFile),
        std::span<const std::uint8_t>(hostFile)};
    const WavDeliveryResult delivery = validateWavDelivery(delivered);
    check(delivery.ok && delivery.error == WavDeliveryError::none &&
              delivery.info.originFrame == f.kOriginFrame &&
              delivery.info.sampleRate == f.kSampleRate &&
              delivery.info.bytesPerFrame == f.kBytesPerFrame &&
              delivery.info.committedFrames == 8 && delivery.info.dataBytes == 32 &&
              delivery.info.riffSize == 36 + 32 + 24 &&
              delivery.info.metadataRangeStart == f.kOriginFrame &&
              delivery.info.metadataRangeEnd ==
                  static_cast<std::uint64_t>(f.kOriginFrame) + 8,
          "assembler-wav: delivery gate accepts the shared origin/rate/bytes/frames/lengths");
    checkDeliveryRejections(programmeFile, hostFile, f.kOriginFrame, f.kSampleRate,
                            f.kBytesPerFrame, 8);
    checkOrderedDeliveryGate(programmeFile, hostFile, f.kOriginFrame, f.kSampleRate,
                             f.kBytesPerFrame, 8);
    checkBoundedMetadataRange(hostFile, f.kOriginFrame);
    checkSampleIntegrity(programmeFile, hostFile);
    const TakeReadbackResult takeReadback =
        validateTakeArtifacts(status, programmeFile, hostFile);
    check(takeReadback.outcome == TakeReadbackOutcome::complete &&
              takeReadback.complete && !takeReadback.recoveredPrefix &&
              takeReadback.artifactsValid && takeReadback.recovered &&
              takeReadback.error == TakeReadbackError::none &&
              takeReadback.acceptedFrames == 8 && takeReadback.committedFrames == 8 &&
              takeReadbackOutcomeName(takeReadback.outcome) == "complete",
          "assembler-wav: complete take readback matches sealed full-length artifacts");
    const auto shortProgramme = rewriteWavFrames(programmeFile, 4, f.kOriginFrame);
    const auto shortHost = rewriteWavFrames(hostFile, 4, f.kOriginFrame);
    const TakeReadbackResult prefixMismatch =
        validateTakeArtifacts(status, shortProgramme, shortHost, 511);
    check(prefixMismatch.outcome == TakeReadbackOutcome::rejected &&
              !prefixMismatch.complete && prefixMismatch.artifactsValid &&
              prefixMismatch.error == TakeReadbackError::artifact_prefix_mismatch,
          "assembler-wav: complete status rejects a valid shorter artifact prefix");
    check(readFile(f.programme.path()) == programmeFile &&
              readFile(f.host.path()) == hostFile,
          "assembler-wav: delivery gate leaves both temporary wav files byte-for-byte unchanged");
    checkOnlyExpectedWavFiles(f.dir.path);
}

void assemblerWriterShortWriteRejectsPartialAndKeepsCommonPrefix() {
    using namespace assembler_test;
    WavTakeFixture f("assembler-wav-short-write");
    // Host accepts exactly the first 4-frame block (16 bytes), then
    // short-writes the second block so the core rejects that batch.
    f.host.setAppendByteBudget(16);

    const auto p0 = sinePayload(0, f.kFramesPerBlock, 440.0, f.kSampleRate);
    const auto h0 = sinePayload(0, f.kFramesPerBlock, 550.0, f.kSampleRate);
    const auto p1 = sinePayload(4, f.kFramesPerBlock, 440.0, f.kSampleRate);
    const auto h1 = sinePayload(4, f.kFramesPerBlock, 550.0, f.kSampleRate);

    check(f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Programme, p0, 0,
                             f.kFramesPerBlock)
              .ok,
          "assembler-wav: short-write interval 0 Programme stored");
    check(f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Host, h0, 0, f.kFramesPerBlock)
              .committed,
          "assembler-wav: short-write interval 0 commits");
    const mw::WriterResult pumped0 = f.writer.pumpOnce();
    check(pumped0.ok && pumped0.hadBlock, "assembler-wav: short-write interval 0 pushed");
    check(f.programme.writtenFrames() == f.kFramesPerBlock &&
              f.host.writtenFrames() == f.kFramesPerBlock,
          "assembler-wav: short-write first block written to both sinks");

    check(f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Programme, p1, 4,
                             f.kFramesPerBlock)
              .ok,
          "assembler-wav: short-write interval 1 Programme stored");
    check(f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Host, h1, 4, f.kFramesPerBlock)
              .committed,
          "assembler-wav: short-write interval 1 staged");
    const auto p2 = sinePayload(8, f.kFramesPerBlock, 440.0, f.kSampleRate);
    const ma::AssemblerResult pendingPartial =
        f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Programme, p2, 8,
                           f.kFramesPerBlock);
    check(pendingPartial.ok && !pendingPartial.committed &&
              f.assembler.status().presentTracks == 1,
          "assembler-wav: short-write partial interval never enqueued");

    const mw::WriterResult failed = f.writer.pumpOnce();
    check(!failed.ok && failed.error == mw::WriterError::sink && failed.hadBlock,
          "assembler-wav: short write is reported as an explicit sink failure");
    check(f.writer.phase() == mw::WriterPhase::failed &&
              f.writer.error() == mw::WriterError::sink,
          "assembler-wav: failed writer preserves sink error without finishing");
    const mt::CoordinatorStatus failedStatus = f.take.status();
    check(failedStatus.phase == mt::CoordinatorPhase::failed &&
              failedStatus.error == mt::CoordinatorError::sink &&
              failedStatus.acceptedFrames == 8 && failedStatus.committedFrames == 4 &&
              failedStatus.multi.has_value() &&
              failedStatus.multi->phase == MultiTrackPhase::failed &&
              failedStatus.multi->reason == MultiTrackError::sink &&
              failedStatus.multi->accepted == 4 && failedStatus.multi->committed == 4 &&
              failedStatus.multi->recovered,
          "assembler-wav: coordinator fails clearly and seals the 4-frame common prefix");

    // The rejected second interval and pending partial must not pollute
    // the actual files: both are sealed to the shared 4-frame prefix
    // with the same declared origin and their own first-block samples.
    const auto programmeFile = readFile(f.programme.path());
    const auto hostFile = readFile(f.host.path());
    verifyWavHeaderWithOrigin(programmeFile, 1, f.kSampleRate, 4, f.kOriginFrame);
    verifyWavHeaderWithOrigin(hostFile, 1, f.kSampleRate, 4, f.kOriginFrame);
    check(std::vector<std::uint8_t>(programmeFile.begin() + 44,
                                    programmeFile.begin() + 44 +
                                        static_cast<std::ptrdiff_t>(p0.size())) == p0,
          "assembler-wav: short-write programme file keeps only its committed samples");
    check(std::vector<std::uint8_t>(hostFile.begin() + 44,
                                    hostFile.begin() + 44 +
                                        static_cast<std::ptrdiff_t>(h0.size())) == h0,
          "assembler-wav: short-write host file keeps only its committed samples");
    check(programmeFile.size() == 44 + p0.size() + 24 &&
              hostFile.size() == 44 + h0.size() + 24,
          "assembler-wav: rejected interval bytes are absent from both files");

    // Close the failed staging ring through the real producer ack without
    // sealing or writing either sink again.
    check(f.writer.requestAbort(st::StagingAbortReason::interrupted),
          "assembler-wav: writer requests abort from failed state");
    check(f.staging.status().phase == st::StagingPhase::aborting &&
              !f.staging.status().producerQuiesced,
          "assembler-wav: abort waits for the producer ack");
    const ma::AssemblerResult stopped = f.assembler.stop();
    check(stopped.ok && f.assembler.status().phase == ma::AssemblerPhase::stopped &&
              f.assembler.status().presentTracks == 0,
          "assembler-wav: stop drops the pending partial and acks the abort");
    const mw::WriterResult cleaned = f.writer.completeAbort();
    check(cleaned.ok && f.writer.phase() == mw::WriterPhase::failed &&
              f.writer.error() == mw::WriterError::sink,
          "assembler-wav: failed cleanup preserves the first sink error");
    check(f.staging.status().phase == st::StagingPhase::aborted &&
              f.staging.status().pending == 0 && f.staging.status().enqueued == 2,
          "assembler-wav: failed staging abort drops no extra block");
    check(f.take.status().phase == mt::CoordinatorPhase::failed &&
              f.take.status().error == mt::CoordinatorError::sink &&
              f.take.status().committedFrames == 4,
          "assembler-wav: failed take stays failed without a second seal");
    check(readFile(f.programme.path()) == programmeFile &&
              readFile(f.host.path()) == hostFile,
          "assembler-wav: cleanup leaves the sealed wav files byte-for-byte unchanged");
    const mt::CoordinatorStatus sealedFailure = f.take.status();
    const TakeReadbackResult takeReadback =
        validateTakeArtifacts(sealedFailure, programmeFile, hostFile, 531);
    check(takeReadback.outcome == TakeReadbackOutcome::recovered_common_prefix &&
              !takeReadback.complete && takeReadback.recoveredPrefix &&
              takeReadback.artifactsValid && takeReadback.recovered &&
              takeReadback.error == TakeReadbackError::none &&
              takeReadback.acceptedFrames == 8 && takeReadback.committedFrames == 4 &&
              takeReadbackOutcomeName(takeReadback.outcome) == "recovered_common_prefix",
          "assembler-wav: valid failed short-write artifacts are only a recovered prefix");
    checkOnlyExpectedWavFiles(f.dir.path);
}

void assemblerWriterAbortAfterDeliveredPrefixRecoversCommonPrefix() {
    using namespace assembler_test;
    WavTakeFixture f("assembler-wav-abort");
    const auto p0 = sinePayload(0, f.kFramesPerBlock, 440.0, f.kSampleRate);
    const auto h0 = sinePayload(0, f.kFramesPerBlock, 550.0, f.kSampleRate);
    check(f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Programme, p0, 0,
                             f.kFramesPerBlock)
              .ok,
          "assembler-wav: abort fixture interval 0 Programme stored");
    check(f.assembler.accept(f.ticket, f.domain, auth::TrackKind::Host, h0, 0,
                             f.kFramesPerBlock)
              .committed,
          "assembler-wav: abort fixture interval 0 commits");
    const mw::WriterResult pumped = f.writer.pumpOnce();
    check(pumped.ok && pumped.hadBlock &&
              f.programme.writtenFrames() == f.kFramesPerBlock &&
              f.host.writtenFrames() == f.kFramesPerBlock,
          "assembler-wav: abort fixture delivers one complete block");

    const mt::TakeResult aborted =
        f.take.abort(f.ticket, mt::AbortReason::interrupted);
    check(!aborted.ok && aborted.error == auth::TakeError::fault,
          "assembler-wav: current ticket abort fails the take explicitly");
    const mt::CoordinatorStatus status = f.take.status();
    check(status.phase == mt::CoordinatorPhase::failed &&
              status.error == mt::CoordinatorError::interrupted &&
              status.authorizationError == auth::TakeError::fault &&
              status.acceptedFrames == 4 && status.committedFrames == 4 &&
              status.multi.has_value() &&
              status.multi->phase == MultiTrackPhase::cancelled &&
              status.multi->accepted == 4 && status.multi->committed == 4 &&
              status.multi->recovered,
          "assembler-wav: aborted take seals the delivered 4-frame common prefix");

    const auto programmeFile = readFile(f.programme.path());
    const auto hostFile = readFile(f.host.path());
    verifyWavHeaderWithOrigin(programmeFile, 1, f.kSampleRate, 4, f.kOriginFrame);
    verifyWavHeaderWithOrigin(hostFile, 1, f.kSampleRate, 4, f.kOriginFrame);
    check(std::vector<std::uint8_t>(programmeFile.begin() + 44,
                                    programmeFile.begin() + 44 +
                                        static_cast<std::ptrdiff_t>(p0.size())) == p0 &&
              std::vector<std::uint8_t>(hostFile.begin() + 44,
                                        hostFile.begin() + 44 +
                                            static_cast<std::ptrdiff_t>(h0.size())) == h0,
          "assembler-wav: aborted files hold exactly the delivered prefix samples");
    const TakeReadbackResult takeReadback =
        validateTakeArtifacts(status, programmeFile, hostFile, 541);
    check(takeReadback.outcome == TakeReadbackOutcome::recovered_common_prefix &&
              !takeReadback.complete && takeReadback.recoveredPrefix &&
              takeReadback.artifactsValid && takeReadback.recovered &&
              takeReadback.error == TakeReadbackError::none &&
              takeReadback.acceptedFrames == 4 && takeReadback.committedFrames == 4,
          "assembler-wav: structurally valid aborted artifacts never become complete");
    checkOnlyExpectedWavFiles(f.dir.path);
}

void assemblerWriterMockSinkFailureRecoversCommonPrefix() {
    using namespace assembler_test;
    TempDir dir;
    DisposableWavSink programme(dir.path, "programme.wav", 1, 48000);
    DisposableWavSink host(dir.path, "host.wav", 1, 48000);
    check(programme.ok() && host.ok(), "assembler-wav: mock-failure sinks created");
    constexpr std::uint32_t kOrigin = 480;
    programme.setOriginFrame(kOrigin);
    host.setOriginFrame(kOrigin);
    FailOnAppendSink programmeSink(programme);
    FailOnAppendSink hostSink(host);
    hostSink.failOnCall = 2;
    mt::MultiTrackTakeCoordinator take(4);
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    const std::array<mt::SinkBinding, 2> bindings{{
        mt::SinkBinding{auth::TrackKind::Programme, &programmeSink},
        mt::SinkBinding{auth::TrackKind::Host, &hostSink}}};
    constexpr char kDestination[] = "wav-mock-sink-failure";
    check(take.arm(auth::ArmRequest{auth::TakeSource::LocalForeground, true, roster,
                                    kDestination, 1})
              .ok,
          "assembler-wav: mock-failure take arms");
    check(take.bindSinks(bindings, kDestination, 1).ok,
          "assembler-wav: mock-failure take binds in plan order");
    const auto [beginResult, ticketOpt] = take.begin(1);
    check(beginResult.ok && ticketOpt.has_value(),
          "assembler-wav: mock-failure take issues a ticket");

    const auto p0 = sinePayload(0, 4, 440.0, 48000);
    const auto h0 = sinePayload(0, 4, 550.0, 48000);
    const auto p1 = sinePayload(4, 4, 440.0, 48000);
    const auto h1 = sinePayload(4, 4, 550.0, 48000);
    check(take.push(*ticketOpt, framesOf({&p0, &h0}), 4, 0).ok,
          "assembler-wav: mock-failure first block succeeds");
    const auth::TakeResult failed =
        take.push(*ticketOpt, framesOf({&p1, &h1}), 4, 4);
    check(!failed.ok && failed.error == auth::TakeError::fault,
          "assembler-wav: mock host sink failure fails the second block");
    const mt::CoordinatorStatus status = take.status();
    check(status.phase == mt::CoordinatorPhase::failed &&
              status.error == mt::CoordinatorError::sink &&
              status.authorizationError == auth::TakeError::fault &&
              status.acceptedFrames == 8 && status.committedFrames == 4 &&
              status.multi.has_value() &&
              status.multi->phase == MultiTrackPhase::failed &&
              status.multi->reason == MultiTrackError::sink &&
              status.multi->accepted == 4 && status.multi->committed == 4 &&
              status.multi->recovered,
          "assembler-wav: mock sink failure seals the 4-frame common prefix");

    const auto programmeFile = readFile(programme.path());
    const auto hostFile = readFile(host.path());
    verifyWavHeaderWithOrigin(programmeFile, 1, 48000, 4, kOrigin);
    verifyWavHeaderWithOrigin(hostFile, 1, 48000, 4, kOrigin);
    check(std::vector<std::uint8_t>(programmeFile.begin() + 44,
                                    programmeFile.begin() + 44 +
                                        static_cast<std::ptrdiff_t>(p0.size())) == p0 &&
              std::vector<std::uint8_t>(hostFile.begin() + 44,
                                        hostFile.begin() + 44 +
                                            static_cast<std::ptrdiff_t>(h0.size())) == h0,
          "assembler-wav: mock-failure files hold only their recovered first block");
    const TakeReadbackResult takeReadback =
        validateTakeArtifacts(status, programmeFile, hostFile, 551);
    check(takeReadback.outcome == TakeReadbackOutcome::recovered_common_prefix &&
              !takeReadback.complete && takeReadback.recoveredPrefix &&
              takeReadback.artifactsValid && takeReadback.recovered &&
              takeReadback.error == TakeReadbackError::none &&
              takeReadback.acceptedFrames == 8 && takeReadback.committedFrames == 4,
          "assembler-wav: mock sink failure keeps accepted 8 distinct from prefix 4");
    checkOnlyExpectedWavFiles(dir.path);
}

void captureSeamDisposableWavCompleteAndMetadataClassification() {
    using namespace assembler_test;
    std::filesystem::path tempPath;
    {
        CaptureSeamWavFixture f("capture-seam-wav-complete");
        tempPath = f.dir.path;
        CaptureFrames p0 = captureFrames(auth::TrackKind::Programme, 0);
        CaptureFrames h0 = captureFrames(auth::TrackKind::Host, 0);
        CaptureFrames g0 = captureFrames(auth::TrackKind::Guest, 0);
        CaptureFrames p1 = captureFrames(auth::TrackKind::Programme, 4);
        CaptureFrames h1 = captureFrames(auth::TrackKind::Host, 4);
        CaptureFrames g1 = captureFrames(auth::TrackKind::Guest, 4);
        const CaptureBlocks b0 = captureBatchOf(p0, h0, g0);
        const CaptureBlocks b1 = captureBatchOf(p1, h1, g1);
        const std::array<bool, 3> unmuted{{false, false, false}};
        const std::array<bool, 3> guestMuted{{false, false, true}};

        const auto pushed0 =
            f.producer.pushBlock(f.ticket, f.domain, b0, 0, f.kFramesPerBlock, unmuted);
        check(pushed0.ok && pushed0.committed,
              "capture-seam-wav: block 0 commits through capture producer");
        check(f.writer.pumpOnce().ok, "capture-seam-wav: block 0 pumps to disposable wav sinks");
        const auto pushed1 = f.producer.pushBlock(f.ticket, f.domain, b1,
                                                   f.kFramesPerBlock, f.kFramesPerBlock,
                                                   guestMuted);
        check(pushed1.ok && pushed1.committed,
              "capture-seam-wav: block 1 (Guest muted) commits");
        check(f.writer.pumpOnce().ok, "capture-seam-wav: block 1 pumps");
        check(f.producer.stop().ok, "capture-seam-wav: producer stop acks drain");
        check(f.writer.drainAndFinish().ok && f.writer.phase() == mw::WriterPhase::finished,
              "capture-seam-wav: writer drains and finishes");
        const mt::CoordinatorStatus status = f.take.status();
        check(status.phase == mt::CoordinatorPhase::complete &&
                  status.error == mt::CoordinatorError::none &&
                  status.acceptedFrames == 8 && status.committedFrames == 8 &&
                  status.multi.has_value() &&
                  status.multi->phase == MultiTrackPhase::complete &&
                  status.multi->accepted == 8 && status.multi->committed == 8 &&
                  status.multi->recovered,
              "capture-seam-wav: coordinator completes on the 8-frame common prefix");

        const auto programmeFile = readFile(f.programme.path());
        const auto hostFile = readFile(f.host.path());
        const auto guestFile = readFile(f.guest.path());
        verifyWavHeaderWithOrigin(programmeFile, 2, f.kSampleRate, 8, f.kOriginFrame);
        verifyWavHeaderWithOrigin(hostFile, 2, f.kSampleRate, 8, f.kOriginFrame);
        verifyWavHeaderWithOrigin(guestFile, 2, f.kSampleRate, 8, f.kOriginFrame);
        const auto expectedP = concatBytes(capturePacked(p0), capturePacked(p1));
        const auto expectedH = concatBytes(capturePacked(h0), capturePacked(h1));
        const std::vector<std::uint8_t> mutedGuestBlock(
            CaptureSeamWavFixture::kFramesPerBlock * CaptureSeamWavFixture::kBytesPerFrame, 0);
        const auto expectedG = concatBytes(capturePacked(g0), mutedGuestBlock);
        check(programmeFile.size() == 44 + expectedP.size() + 24 &&
                  hostFile.size() == 44 + expectedH.size() + 24 &&
                  guestFile.size() == 44 + expectedG.size() + 24,
              "capture-seam-wav: actual stereo wav files have header + 8 frames + fwck");
        check(std::equal(expectedP.begin(), expectedP.end(), programmeFile.begin() + 44) &&
                  std::equal(expectedH.begin(), expectedH.end(), hostFile.begin() + 44) &&
                  std::equal(expectedG.begin(), expectedG.end(), guestFile.begin() + 44),
              "capture-seam-wav: sealed files carry exact packed samples and muted Guest zeros");
        const auto g1Packed = capturePacked(g1);
        check(expectedP != expectedH && expectedP != expectedG && expectedH != expectedG &&
                  std::any_of(g1Packed.begin(), g1Packed.end(),
                              [](std::uint8_t b) { return b != 0; }),
              "capture-seam-wav: three stereo sources stay visibly distinct");
        checkOnlyExpectedCaptureWavFiles(f.dir.path);

        const std::array<auth::TrackKind, 3> expectedRoster{
            auth::TrackKind::Programme, auth::TrackKind::Host, auth::TrackKind::Guest};
        const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
            return std::span<const std::uint8_t>(bytes);
        };
        const std::array<WavDeliveryArtifact, 3> delivered{{
            WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{701},
                                spanOf(programmeFile)},
            WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{702},
                                spanOf(hostFile)},
            WavDeliveryArtifact{auth::TrackKind::Guest, WavArtifactIdentity{703},
                                spanOf(guestFile)}}};
        const TakeReadbackResult complete =
            validateTakeReadback(status, expectedRoster, delivered);
        check(complete.outcome == TakeReadbackOutcome::complete && complete.complete &&
                  !complete.recoveredPrefix && complete.artifactsValid && complete.recovered &&
                  complete.error == TakeReadbackError::none &&
                  complete.acceptedFrames == 8 && complete.committedFrames == 8 &&
                  complete.delivery.ok && complete.delivery.info.channels == 2 &&
                  complete.delivery.info.bytesPerFrame == 8 &&
                  complete.delivery.info.originFrame == f.kOriginFrame &&
                  complete.delivery.info.committedFrames == 8,
              "capture-seam-wav: complete readback matches ordered roster and sealed files");
        const TakeReadbackManifest manifest = buildTakeReadbackManifest(
            status, CaptureSeamWavFixture::kGeneration, expectedRoster, delivered);
        check(manifest.valid && manifest.complete &&
                  manifest.outcome == TakeReadbackOutcome::complete &&
                  manifest.reason == TakeManifestReason::none &&
                  takeManifestReasonName(manifest.reason) == "none" &&
                  manifest.generation == CaptureSeamWavFixture::kGeneration &&
                  manifest.trackCount == 3 &&
                  manifest.roster[0] == auth::TrackKind::Programme &&
                  manifest.roster[1] == auth::TrackKind::Host &&
                  manifest.roster[2] == auth::TrackKind::Guest &&
                  manifest.originFrame == f.kOriginFrame &&
                  manifest.sampleRate == f.kSampleRate &&
                  manifest.bytesPerFrame == f.kBytesPerFrame &&
                  manifest.metadataRangeStart == f.kOriginFrame &&
                  manifest.metadataRangeEnd ==
                      static_cast<std::uint64_t>(f.kOriginFrame) + 8 &&
                  manifest.committedFrames == 8 && manifest.acceptedFrames == 8,
              "capture-seam-wav: manifest records generation, ordered roster, origin and prefix");
        const TakeReadbackManifest wrongGeneration = buildTakeReadbackManifest(
            status, CaptureSeamWavFixture::kGeneration + 1, expectedRoster, delivered);
        check(!wrongGeneration.valid && !wrongGeneration.complete &&
                  wrongGeneration.outcome == TakeReadbackOutcome::rejected &&
                  wrongGeneration.error == TakeReadbackError::generation_mismatch &&
                  wrongGeneration.reason == TakeManifestReason::generation_mismatch &&
                  wrongGeneration.generation == CaptureSeamWavFixture::kGeneration &&
                  wrongGeneration.trackCount == 3,
              "capture-seam-wav: manifest rejects a mismatched generation explicitly");
        mt::CoordinatorStatus forgedStatus = status;
        std::swap(forgedStatus.boundTracks[0], forgedStatus.boundTracks[1]);
        const TakeReadbackManifest wrongRoster = buildTakeReadbackManifest(
            forgedStatus, CaptureSeamWavFixture::kGeneration, expectedRoster, delivered);
        check(!wrongRoster.valid && !wrongRoster.complete &&
                  wrongRoster.outcome == TakeReadbackOutcome::rejected &&
                  wrongRoster.error == TakeReadbackError::roster_mismatch &&
                  wrongRoster.reason == TakeManifestReason::roster_mismatch &&
                  wrongRoster.generation == CaptureSeamWavFixture::kGeneration,
              "capture-seam-wav: manifest rejects a coordinator roster mismatch explicitly");
        const std::array<std::span<const std::uint8_t>, 3> sampleTracks{
            spanOf(programmeFile), spanOf(hostFile), spanOf(guestFile)};
        const WavSampleResult samples = validateWavSampleIntegrity(sampleTracks);
        check(samples.ok && samples.error == WavSampleError::none &&
                  samples.scannedTracks == 3 && samples.scannedFrames == 24,
              "capture-seam-wav: finite sample gate accepts all three actual stereo files");

        // Wrong metadata is classified explicitly as a rejected readback,
        // not as complete or as a recovered prefix, and never edits the file.
        const std::size_t fwck = 44 + 8 * 8;
        auto badOrigin = hostFile;
        badOrigin[fwck + 8] ^= 1;
        auto badOriginArtifacts = delivered;
        badOriginArtifacts[1].bytes = spanOf(badOrigin);
        const TakeReadbackResult originMismatch =
            validateTakeReadback(status, expectedRoster, badOriginArtifacts);
        check(originMismatch.outcome == TakeReadbackOutcome::rejected &&
                  !originMismatch.complete && !originMismatch.recoveredPrefix &&
                  !originMismatch.artifactsValid &&
                  originMismatch.error == TakeReadbackError::artifacts_invalid &&
                  originMismatch.delivery.error == WavDeliveryError::origin_mismatch,
              "capture-seam-wav: wrong fwck origin metadata is rejected explicitly");
        auto badRate = hostFile;
        const std::uint32_t otherRate = f.kSampleRate + 1;
        writeU32LE(badRate, 24, otherRate);
        writeU32LE(badRate, 28, otherRate * CaptureSeamWavFixture::kBytesPerFrame);
        writeU32LE(badRate, fwck + 12, otherRate);
        auto badRateArtifacts = delivered;
        badRateArtifacts[1].bytes = spanOf(badRate);
        const TakeReadbackResult rateMismatch =
            validateTakeReadback(status, expectedRoster, badRateArtifacts);
        check(rateMismatch.outcome == TakeReadbackOutcome::rejected &&
                  !rateMismatch.artifactsValid &&
                  rateMismatch.error == TakeReadbackError::artifacts_invalid &&
                  rateMismatch.delivery.error == WavDeliveryError::rate_mismatch,
              "capture-seam-wav: wrong sample-rate metadata is rejected explicitly");
        check(readFile(f.programme.path()) == programmeFile &&
                  readFile(f.host.path()) == hostFile &&
                  readFile(f.guest.path()) == guestFile,
              "capture-seam-wav: readback and metadata classification leave files unchanged");
        checkOnlyExpectedCaptureWavFiles(f.dir.path);
    }
    std::error_code ec;
    check(!std::filesystem::exists(tempPath, ec) && !ec,
          "capture-seam-wav: unique temporary fixture directory is cleaned up");
}

void captureSeamDisposableWavShortWriteRecoversPrefix() {
    using namespace assembler_test;
    std::filesystem::path tempPath;
    {
        CaptureSeamWavFixture f("capture-seam-wav-short");
        tempPath = f.dir.path;
        f.host.setAppendByteBudget(CaptureSeamWavFixture::kFramesPerBlock *
                                   CaptureSeamWavFixture::kBytesPerFrame);
        CaptureFrames p0 = captureFrames(auth::TrackKind::Programme, 0);
        CaptureFrames h0 = captureFrames(auth::TrackKind::Host, 0);
        CaptureFrames g0 = captureFrames(auth::TrackKind::Guest, 0);
        CaptureFrames p1 = captureFrames(auth::TrackKind::Programme, 4);
        CaptureFrames h1 = captureFrames(auth::TrackKind::Host, 4);
        CaptureFrames g1 = captureFrames(auth::TrackKind::Guest, 4);
        const CaptureBlocks b0 = captureBatchOf(p0, h0, g0);
        const CaptureBlocks b1 = captureBatchOf(p1, h1, g1);
        const std::array<bool, 3> unmuted{{false, false, false}};

        check(f.producer
                      .pushBlock(f.ticket, f.domain, b0, 0, f.kFramesPerBlock, unmuted)
                      .committed &&
                  f.writer.pumpOnce().ok,
              "capture-seam-wav: short-write first block commits and writes");
        check(f.producer
                  .pushBlock(f.ticket, f.domain, b1, f.kFramesPerBlock, f.kFramesPerBlock,
                             unmuted)
                  .committed,
              "capture-seam-wav: second block commits to staging");
        const mw::WriterResult failed = f.writer.pumpOnce();
        check(!failed.ok && failed.error == mw::WriterError::sink && failed.hadBlock,
              "capture-seam-wav: short write is reported as an explicit sink failure");
        const mt::CoordinatorStatus failedStatus = f.take.status();
        check(failedStatus.phase == mt::CoordinatorPhase::failed &&
                  failedStatus.error == mt::CoordinatorError::sink &&
                  failedStatus.acceptedFrames == 8 && failedStatus.committedFrames == 4 &&
                  failedStatus.multi.has_value() &&
                  failedStatus.multi->phase == MultiTrackPhase::failed &&
                  failedStatus.multi->recovered,
              "capture-seam-wav: short write fails take and keeps the 4-frame common prefix");

        const auto programmeFile = readFile(f.programme.path());
        const auto hostFile = readFile(f.host.path());
        const auto guestFile = readFile(f.guest.path());
        verifyWavHeaderWithOrigin(programmeFile, 2, f.kSampleRate, 4, f.kOriginFrame);
        verifyWavHeaderWithOrigin(hostFile, 2, f.kSampleRate, 4, f.kOriginFrame);
        verifyWavHeaderWithOrigin(guestFile, 2, f.kSampleRate, 4, f.kOriginFrame);
        const auto expectedP = capturePacked(p0);
        const auto expectedH = capturePacked(h0);
        const auto expectedG = capturePacked(g0);
        check(programmeFile.size() == 44 + expectedP.size() + 24 &&
                  hostFile.size() == 44 + expectedH.size() + 24 &&
                  guestFile.size() == 44 + expectedG.size() + 24,
              "capture-seam-wav: short-write files are truncated to the common prefix");
        check(std::equal(expectedP.begin(), expectedP.end(), programmeFile.begin() + 44) &&
                  std::equal(expectedH.begin(), expectedH.end(), hostFile.begin() + 44) &&
                  std::equal(expectedG.begin(), expectedG.end(), guestFile.begin() + 44),
              "capture-seam-wav: recovered prefix keeps exactly block-0 packed samples");
        check(failedStatus.multi->committed == CaptureSeamWavFixture::kFramesPerBlock &&
                  failedStatus.multi->recovered,
              "capture-seam-wav: common prefix sealed to the shared 4-frame prefix");

        check(f.writer.requestAbort(st::StagingAbortReason::interrupted),
              "capture-seam-wav: writer requests abort after sink failure");
        const auto stopped = f.producer.stop();
        check(stopped.ok && f.producer.phase() == fw::test::CaptureProducerPhase::stopped,
              "capture-seam-wav: producer stop acks the pending abort");
        check(f.writer.completeAbort().ok && f.writer.phase() == mw::WriterPhase::failed &&
                  f.writer.error() == mw::WriterError::sink,
              "capture-seam-wav: failed cleanup preserves the original sink failure");
        check(f.staging.status().phase == st::StagingPhase::aborted &&
                  f.take.status().phase == mt::CoordinatorPhase::failed &&
                  f.take.status().committedFrames == 4,
              "capture-seam-wav: staging aborts without extra seal or rewrite");
        check(readFile(f.programme.path()) == programmeFile &&
                  readFile(f.host.path()) == hostFile &&
                  readFile(f.guest.path()) == guestFile,
              "capture-seam-wav: abort cleanup leaves retained prefix files unchanged");

        const std::array<auth::TrackKind, 3> expectedRoster{
            auth::TrackKind::Programme, auth::TrackKind::Host, auth::TrackKind::Guest};
        const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
            return std::span<const std::uint8_t>(bytes);
        };
        const std::array<WavDeliveryArtifact, 3> delivered{{
            WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{711},
                                spanOf(programmeFile)},
            WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{712},
                                spanOf(hostFile)},
            WavDeliveryArtifact{auth::TrackKind::Guest, WavArtifactIdentity{713},
                                spanOf(guestFile)}}};
        const TakeReadbackResult recovered =
            validateTakeReadback(f.take.status(), expectedRoster, delivered);
        check(recovered.outcome == TakeReadbackOutcome::recovered_common_prefix &&
                  !recovered.complete && recovered.recoveredPrefix && recovered.artifactsValid &&
                  recovered.recovered && recovered.error == TakeReadbackError::none &&
                  recovered.acceptedFrames == 8 && recovered.committedFrames == 4 &&
                  takeReadbackOutcomeName(recovered.outcome) == "recovered_common_prefix",
              "capture-seam-wav: short-write artifacts classify only as recovered common prefix");
        const TakeReadbackManifest recoveredManifest = buildTakeReadbackManifest(
            f.take.status(), CaptureSeamWavFixture::kGeneration, expectedRoster, delivered);
        check(recoveredManifest.valid && !recoveredManifest.complete &&
                  recoveredManifest.outcome == TakeReadbackOutcome::recovered_common_prefix &&
                  recoveredManifest.reason == TakeManifestReason::recovered_common_prefix &&
                  takeManifestReasonName(recoveredManifest.reason) ==
                      "recovered_common_prefix" &&
                  recoveredManifest.generation == CaptureSeamWavFixture::kGeneration &&
                  recoveredManifest.originFrame == f.kOriginFrame &&
                  recoveredManifest.committedFrames == CaptureSeamWavFixture::kFramesPerBlock &&
                  recoveredManifest.acceptedFrames == 8,
              "capture-seam-wav: recovered prefix manifest keeps explicit incomplete reason");
        checkOnlyExpectedCaptureWavFiles(f.dir.path);
    }
    std::error_code ec;
    check(!std::filesystem::exists(tempPath, ec) && !ec,
          "capture-seam-wav: short-write unique temporary fixture directory is cleaned up");
}

void happyPathThreeTracks() {
    TempDir dir;
    DisposableWavSink programme(dir.path, "programme.wav", 1, 48000);
    DisposableWavSink host(dir.path, "host.wav", 1, 48000);
    DisposableWavSink guest(dir.path, "guest.wav", 1, 48000);
    check(programme.ok() && host.ok() && guest.ok(), "wav: all three sinks constructed");
    MultiTrack tracks(4);
    check(tracks.addTrack("programme", &programme), "wav: add programme");
    check(tracks.addTrack("host", &host), "wav: add host");
    check(tracks.addTrack("guest", &guest), "wav: add guest");
    check(tracks.begin(), "wav: begin");

    const auto p1 = sinePayload(0, 4, 440.0, 48000);
    const auto h1 = sinePayload(0, 4, 550.0, 48000);
    const auto g1 = sinePayload(0, 4, 660.0, 48000);
    check(tracks.push(framesOf({&p1, &h1, &g1}), 4, 0), "wav: push batch 1");
    tracks.setMuted(2, true); // Guest silent for batch 2 only.
    const auto p2 = sinePayload(4, 4, 440.0, 48000);
    const auto h2 = sinePayload(4, 4, 550.0, 48000);
    const auto g2 = sinePayload(4, 4, 660.0, 48000);
    check(tracks.push(framesOf({&p2, &h2, &g2}), 4, 4), "wav: push batch 2");
    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete && done.accepted == 8,
          "wav: run completes with 8 frames");

    const auto pFile = readFile(programme.path());
    const auto hFile = readFile(host.path());
    const auto gFile = readFile(guest.path());
    verifyWavHeader(pFile, 1, 48000, 8);
    verifyWavHeader(hFile, 1, 48000, 8);
    verifyWavHeader(gFile, 1, 48000, 8);
    std::vector<std::uint8_t> expectedProgramme(p1.begin(), p1.end());
    expectedProgramme.insert(expectedProgramme.end(), p2.begin(), p2.end());
    check(std::vector<std::uint8_t>(pFile.begin() + 44, pFile.end()) == expectedProgramme,
          "wav: programme data is its two batches");
    check(std::vector<std::uint8_t>(hFile.begin() + 44, hFile.end()).size() == 32,
          "wav: host data length");
    check(std::memcmp(hFile.data() + 44, h1.data(), h1.size()) == 0 &&
              std::memcmp(hFile.data() + 44 + h1.size(), h2.data(), h2.size()) == 0,
          "wav: host data is its two batches");
    check(std::memcmp(gFile.data() + 44, g1.data(), g1.size()) == 0, "wav: guest batch 1 real");
    check(std::all_of(gFile.begin() + 44 + g1.size(), gFile.end(),
                      [](std::uint8_t byte) { return byte == 0; }),
          "wav: muted guest batch 2 is zero-filled, same length");
}

void shortWriteFallsBackToCommonPrefix() {
    TempDir dir;
    DisposableWavSink programme(dir.path, "programme.wav", 1, 48000);
    DisposableWavSink host(dir.path, "host.wav", 1, 48000);
    DisposableWavSink guest(dir.path, "guest.wav", 1, 48000);
    // Host accepts exactly one batch (4 frames * 4 bytes), then short-writes.
    host.setAppendByteBudget(16);
    MultiTrack tracks(4);
    check(tracks.addTrack("programme", &programme), "prefix: add programme");
    check(tracks.addTrack("host", &host), "prefix: add host");
    check(tracks.addTrack("guest", &guest), "prefix: add guest");
    check(tracks.begin(), "prefix: begin");
    const auto p1 = sinePayload(0, 4, 440.0, 48000);
    const auto h1 = sinePayload(0, 4, 550.0, 48000);
    const auto g1 = sinePayload(0, 4, 660.0, 48000);
    check(tracks.push(framesOf({&p1, &h1, &g1}), 4, 0), "prefix: batch 1 accepted");
    const auto p2 = sinePayload(4, 4, 440.0, 48000);
    const auto h2 = sinePayload(4, 4, 550.0, 48000);
    const auto g2 = sinePayload(4, 4, 660.0, 48000);
    check(!tracks.push(framesOf({&p2, &h2, &g2}), 4, 4), "prefix: batch 2 refused");
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed && failed.reason == MultiTrackError::sink,
          "prefix: failure fails the run");
    check(failed.accepted == 4 && failed.committed == 4 && failed.recovered,
          "prefix: common prefix is 4 and recovered");
    // Programme and guest had already written batch 2; seal must truncate
    // every file back to the common prefix, headers patched to 4 frames.
    for (const auto* sink : {&programme, &host, &guest}) {
        const auto file = readFile(sink->path());
        verifyWavHeader(file, 1, 48000, 4);
        check(sink->writtenFrames() >= 4, "prefix: sink wrote at least the prefix");
    }
    check(std::memcmp(readFile(programme.path()).data() + 44, p1.data(), p1.size()) == 0,
          "prefix: programme file keeps only batch 1");
    check(std::memcmp(readFile(guest.path()).data() + 44, g1.data(), g1.size()) == 0,
          "prefix: guest file keeps only batch 1");
}

void failedSealKeepsUnrecoveredFile() {
    TempDir dir;
    DisposableWavSink programme(dir.path, "programme.wav", 1, 48000);
    DisposableWavSink guest(dir.path, "guest.wav", 1, 48000);
    guest.setFailSeal(true);
    MultiTrack tracks(4);
    check(tracks.addTrack("programme", &programme), "seal: add programme");
    check(tracks.addTrack("guest", &guest), "seal: add guest");
    check(tracks.begin(), "seal: begin");
    const auto p1 = sinePayload(0, 4, 440.0, 48000);
    const auto g1 = sinePayload(0, 4, 660.0, 48000);
    check(tracks.push(framesOf({&p1, &g1}), 4, 0), "seal: push");
    tracks.finish();
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "seal: failed seal forbids complete");
    check(failed.committed == 4 && !failed.recovered, "seal: requested prefix recorded, not recovered");
    const auto pFile = readFile(programme.path());
    verifyWavHeader(pFile, 1, 48000, 4);
    const auto gFile = readFile(guest.path());
    check(gFile.size() == 44 + 16, "seal: unrecovered file still has its 4 frames");
    check(readU32LE(gFile, 40) == 0, "seal: unrecovered header was never patched");
}

// error_code overload: on Windows, exists() on a reserved device
// name (CON, NUL, ...) throws filesystem_error, which would escape
// main() as an uncaught exception. A rejected guard must be reported
// as absent, not crash the whole test.
bool pathAbsent(const std::filesystem::path& path) {
    std::error_code ec;
    return !std::filesystem::exists(path, ec);
}

void constructorGuards() {
    TempDir dir;
    DisposableWavSink missing(dir.path / "no-such-dir", "x.wav", 1, 48000);
    check(!missing.ok(), "guard: missing directory refused");
    DisposableWavSink badChannels(dir.path, "bad.wav", 3, 48000);
    check(!badChannels.ok(), "guard: 3 channels refused");
    check(pathAbsent(dir.path / "bad.wav"), "guard: no file for bad channels");
    DisposableWavSink escape(dir.path, "../escape.wav", 1, 48000);
    check(!escape.ok(), "guard: path-escaping basename refused");
    check(pathAbsent(dir.path.parent_path() / "escape.wav"), "guard: no escaped file");
    for (const char* bad : {"CON.wav", "com1.wav", "NUL", "lpt9.wav", "x:y.wav", ".hidden.wav",
                            "bad name.wav", "trailing.", "-lead.wav", ""}) {
        DisposableWavSink rejected(dir.path, bad, 1, 48000);
        check(!rejected.ok(), "guard: unsafe basename refused");
        if (!std::string_view(bad).empty())
            check(pathAbsent(dir.path / bad), "guard: no file for unsafe basename");
    }
    DisposableWavSink hugeRate(dir.path, "huge.wav", 1, 0xFFFFFFFFu);
    check(!hugeRate.ok(), "guard: byte-rate overflow sample rate refused");
    check(pathAbsent(dir.path / "huge.wav"), "guard: no file for overflow rate");
    DisposableWavSink first(dir.path, "same.wav", 1, 48000);
    check(first.ok(), "guard: first sink ok");
    DisposableWavSink second(dir.path, "same.wav", 1, 48000);
    check(!second.ok(), "guard: overwriting an existing file refused");
}

void firstFrameConsistency() {
    TempDir dir;
    DisposableWavSink sink(dir.path, "ordered.wav", 1, 48000);
    check(sink.ok(), "order: sink ok");
    const auto batch0 = sinePayload(0, 4, 440.0, 48000);
    const auto batch4 = sinePayload(4, 4, 440.0, 48000);
    check(!sink.append(batch0, 4), "order: first append must start at frame 0");
    check(sink.append(batch0, 0), "order: append at frame 0 accepted");
    check(!sink.append(batch0, 0), "order: duplicate firstFrame refused");
    check(!sink.append(batch4, 8), "order: skipped frames refused");
    check(sink.append(batch4, 4), "order: contiguous append accepted");
    check(sink.writtenFrames() == 8, "order: 8 frames written");
    check(sink.seal(8), "order: seal to 8");
    verifyWavHeader(readFile(sink.path()), 1, 48000, 8);
    check(!sink.seal(8), "order: second seal refused");
}

void flushFailureIsNotRecovered() {
    TempDir dir;
    DisposableWavSink programme(dir.path, "programme.wav", 1, 48000);
    DisposableWavSink guest(dir.path, "guest.wav", 1, 48000);
    guest.setFailFlush(true);
    MultiTrack tracks(4);
    check(tracks.addTrack("programme", &programme), "flush: add programme");
    check(tracks.addTrack("guest", &guest), "flush: add guest");
    check(tracks.begin(), "flush: begin");
    const auto p1 = sinePayload(0, 4, 440.0, 48000);
    const auto g1 = sinePayload(0, 4, 660.0, 48000);
    check(tracks.push(framesOf({&p1, &g1}), 4, 0), "flush: push");
    tracks.finish();
    const MultiTrackStatus failed = tracks.status();
    check(failed.phase == MultiTrackPhase::failed, "flush: flush failure forbids complete");
    check(failed.committed == 4 && !failed.recovered, "flush: requested prefix recorded, not recovered");
    verifyWavHeader(readFile(programme.path()), 1, 48000, 4);
    const auto gFile = readFile(guest.path());
    check(gFile.size() == 44 + 16, "flush: unrecovered file keeps its 4 frames");
    check(readU32LE(gFile, 40) == 0, "flush: unrecovered header was never patched");
}

void stereoSmoke() {
    TempDir dir;
    DisposableWavSink left(dir.path, "left.wav", 2, 44100);
    DisposableWavSink right(dir.path, "right.wav", 2, 44100);
    check(left.ok() && right.ok(), "stereo: sinks ok");
    MultiTrack tracks(8);
    check(tracks.addTrack("left", &left), "stereo: add left");
    check(tracks.addTrack("right", &right), "stereo: add right");
    check(tracks.begin(), "stereo: begin");
    // Two interleaved stereo frames per track: (L, R) pairs.
    auto stereoPayload = [](std::initializer_list<std::pair<float, float>> frames) {
        std::vector<std::uint8_t> bytes;
        for (const auto& frame : frames) {
            for (const float value : {frame.first, frame.second}) {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                bytes.push_back(static_cast<std::uint8_t>(bits & 0xff));
                bytes.push_back(static_cast<std::uint8_t>((bits >> 8) & 0xff));
                bytes.push_back(static_cast<std::uint8_t>((bits >> 16) & 0xff));
                bytes.push_back(static_cast<std::uint8_t>((bits >> 24) & 0xff));
            }
        }
        return bytes;
    };
    const auto leftPayload = stereoPayload({{0.25f, -0.25f}, {0.5f, -0.5f}});
    const auto rightPayload = stereoPayload({{0.125f, -0.125f}, {0.375f, -0.375f}});
    check(tracks.push(framesOf({&leftPayload, &rightPayload}), 2, 0), "stereo: push");
    tracks.finish();
    check(tracks.status().phase == MultiTrackPhase::complete, "stereo: complete");
    verifyWavHeader(readFile(left.path()), 2, 44100, 2);
    verifyWavHeader(readFile(right.path()), 2, 44100, 2);
}

void clockOriginHappyPathThreeTracks() {
    TempDir dir;
    DisposableWavSink programme(dir.path, "programme.wav", 1, 48000);
    DisposableWavSink host(dir.path, "host.wav", 1, 48000);
    DisposableWavSink guest(dir.path, "guest.wav", 1, 48000);
    check(programme.ok() && host.ok() && guest.ok(), "fwck: all three sinks constructed");
    programme.setOriginFrame(100);
    host.setOriginFrame(200);
    guest.setOriginFrame(300);
    MultiTrack tracks(4);
    check(tracks.addTrack("programme", &programme), "fwck: add programme");
    check(tracks.addTrack("host", &host), "fwck: add host");
    check(tracks.addTrack("guest", &guest), "fwck: add guest");
    check(tracks.begin(), "fwck: begin");
    const auto p1 = sinePayload(0, 4, 440.0, 48000);
    const auto h1 = sinePayload(0, 4, 550.0, 48000);
    const auto g1 = sinePayload(0, 4, 660.0, 48000);
    check(tracks.push(framesOf({&p1, &h1, &g1}), 4, 0), "fwck: push batch 1");
    const auto p2 = sinePayload(4, 4, 440.0, 48000);
    const auto h2 = sinePayload(4, 4, 550.0, 48000);
    const auto g2 = sinePayload(4, 4, 660.0, 48000);
    check(tracks.push(framesOf({&p2, &h2, &g2}), 4, 4), "fwck: push batch 2");
    tracks.finish();
    const MultiTrackStatus done = tracks.status();
    check(done.phase == MultiTrackPhase::complete && done.accepted == 8,
          "fwck: run completes with 8 frames");
    verifyWavHeaderWithOrigin(readFile(programme.path()), 1, 48000, 8, 100);
    verifyWavHeaderWithOrigin(readFile(host.path()), 1, 48000, 8, 200);
    verifyWavHeaderWithOrigin(readFile(guest.path()), 1, 48000, 8, 300);
    const auto pFile = readFile(programme.path());
    std::vector<std::uint8_t> expectedProgramme(p1.begin(), p1.end());
    expectedProgramme.insert(expectedProgramme.end(), p2.begin(), p2.end());
    check(std::vector<std::uint8_t>(pFile.begin() + 44, pFile.begin() + 44 + expectedProgramme.size()) ==
              expectedProgramme,
          "fwck: programme data is its two batches before fwck");
}

void noOriginEndsAtData() {
    TempDir dir;
    DisposableWavSink sink(dir.path, "plain.wav", 1, 48000);
    check(sink.ok(), "no-origin: sink ok");
    check(sink.append(sinePayload(0, 4, 440.0, 48000), 0), "no-origin: append");
    check(sink.seal(4), "no-origin: seal");
    verifyWavHeader(readFile(sink.path()), 1, 48000, 4);
}

void originAfterFirstAppendIsIgnored() {
    TempDir dir;
    DisposableWavSink sink(dir.path, "late.wav", 1, 48000);
    check(sink.ok(), "late-origin: sink ok");
    check(sink.append(sinePayload(0, 4, 440.0, 48000), 0), "late-origin: append");
    sink.setOriginFrame(999); // Too late: a first append has happened.
    check(sink.seal(4), "late-origin: seal");
    verifyWavHeader(readFile(sink.path()), 1, 48000, 4);
}

void originSetButSealFailsLeavesNoFwck() {
    TempDir dir;
    DisposableWavSink sealFail(dir.path, "sealfail.wav", 1, 48000);
    DisposableWavSink flushFail(dir.path, "flushfail.wav", 1, 48000);
    sealFail.setOriginFrame(42);
    flushFail.setOriginFrame(43);
    sealFail.setFailSeal(true);
    flushFail.setFailFlush(true);
    check(sealFail.ok() && flushFail.ok(), "failed-fwck: sinks ok");
    check(sealFail.append(sinePayload(0, 4, 440.0, 48000), 0), "failed-fwck: seal-fail append");
    check(flushFail.append(sinePayload(0, 4, 440.0, 48000), 0), "failed-fwck: flush-fail append");
    check(!sealFail.seal(4), "failed-fwck: failSeal seal refused");
    check(!flushFail.seal(4), "failed-fwck: failFlush seal refused");
    for (const auto* sink : {&sealFail, &flushFail}) {
        const auto file = readFile(sink->path());
        check(file.size() == 44 + 16, "failed-fwck: no fwck chunk after failed seal");
        check(readU32LE(file, 40) == 0, "failed-fwck: data size never patched");
        check(readU32LE(file, 4) == 36, "failed-fwck: RIFF size never patched");
    }
}

// Minimal exclusive-create round trip, independent of MultiTrack:
// a pre-existing file is never overwritten, a fresh file gets usable
// owner permissions, seal() truncates/patches and the bytes read
// back byte-for-byte, and sealing beyond what was written is an
// error that neither fabricates frames nor patches the header.
void exclusiveCreateSealRoundTrip() {
    TempDir dir;
    const std::vector<std::uint8_t> sentinel = {'S', 'E', 'N', 'T', 'I', 'N', 'E', 'L'};
    {
        std::ofstream existing(dir.path / "existing.wav", std::ios::binary);
        check(existing.good(), "exclusive: create sentinel file");
        existing.write(reinterpret_cast<const char*>(sentinel.data()),
                       static_cast<std::streamsize>(sentinel.size()));
    }
    DisposableWavSink overExisting(dir.path, "existing.wav", 1, 48000);
    check(!overExisting.ok(), "exclusive: pre-existing file refused");
    check(readFile(dir.path / "existing.wav") == sentinel,
          "exclusive: pre-existing file bytes unchanged");

    DisposableWavSink sink(dir.path, "sealed.wav", 1, 48000);
    check(sink.ok(), "exclusive: fresh sink ok");
    std::error_code ec;
    const std::filesystem::perms perms = std::filesystem::status(sink.path(), ec).permissions();
    check(!ec, "exclusive: status readable");
#ifndef _WIN32
    check((perms & std::filesystem::perms::mask) ==
              (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write),
          "exclusive: POSIX mode is 0600");
#else
    check((perms & std::filesystem::perms::owner_read) != std::filesystem::perms::none &&
              (perms & std::filesystem::perms::owner_write) != std::filesystem::perms::none,
          "exclusive: Windows file is owner-readable and owner-writable");
#endif
    const auto payload = sinePayload(0, 2, 440.0, 48000);
    check(sink.append(payload, 0), "exclusive: append 2 frames");
    check(sink.seal(2), "exclusive: seal to 2");
    const auto file = readFile(sink.path());
    verifyWavHeader(file, 1, 48000, 2);
    check(std::vector<std::uint8_t>(file.begin() + 44, file.end()) == payload,
          "exclusive: sealed data reads back byte-for-byte");

    DisposableWavSink overshoot(dir.path, "overshoot.wav", 1, 48000);
    check(overshoot.ok(), "exclusive: overshoot sink ok");
    check(overshoot.append(payload, 0), "exclusive: overshoot append 2 frames");
    check(!overshoot.seal(3), "exclusive: seal beyond written refused");
    const auto unsealed = readFile(overshoot.path());
    check(unsealed.size() == 44 + payload.size(), "exclusive: failed seal keeps written bytes");
    check(readU32LE(unsealed, 40) == 0, "exclusive: failed seal leaves header unpatched");
    check(overshoot.seal(2), "exclusive: seal to written count still succeeds");
    verifyWavHeader(readFile(overshoot.path()), 1, 48000, 2);
}

// Explicit capture-relative-to-WAV-origin mapping at the uint32 frame
// boundary, tied to real tiny synthetic disposable WAV readback. The
// clock domain and ordered roster remain caller-asserted metadata, not
// a hardware clock or provenance proof.
void combinedNthTrackFlushAndSealFailuresKeepExplicitDisposition() {
    using namespace assembler_test;
    for (int mode = 0; mode < 2; ++mode) {
        CaptureSeamWavFixture f(mode == 0 ? "combined-flush-failure" : "combined-seal-failure");
        const bool hostFlush = mode == 0;
        if (hostFlush)
            f.host.setFailFlush(true);
        else
            f.guest.setFailSeal(true);
        const CaptureFrames p0 = captureFrames(auth::TrackKind::Programme, 0);
        const CaptureFrames h0 = captureFrames(auth::TrackKind::Host, 0);
        const CaptureFrames g0 = captureFrames(auth::TrackKind::Guest, 0);
        const CaptureFrames p1 = captureFrames(auth::TrackKind::Programme, 4);
        const CaptureFrames h1 = captureFrames(auth::TrackKind::Host, 4);
        const CaptureFrames g1 = captureFrames(auth::TrackKind::Guest, 4);
        const CaptureBlocks b0 = captureBatchOf(p0, h0, g0);
        const CaptureBlocks b1 = captureBatchOf(p1, h1, g1);
        const std::array<bool, 3> unmuted{{false, false, false}};
        check(f.producer
                      .pushBlock(f.ticket, f.domain, b0, 0, f.kFramesPerBlock, unmuted)
                      .committed &&
                  f.writer.pumpOnce().ok &&
                  f.producer
                      .pushBlock(f.ticket, f.domain, b1, f.kFramesPerBlock,
                                 f.kFramesPerBlock, unmuted)
                      .committed &&
                  f.writer.pumpOnce().ok,
              "combined-seal: two full blocks commit and pump before finish");
        check(f.producer.stop().ok, "combined-seal: producer acks drain");
        const mw::WriterResult finished = f.writer.drainAndFinish();
        check(!finished.ok && finished.error == mw::WriterError::seal &&
                  f.writer.phase() == mw::WriterPhase::failed &&
                  f.writer.error() == mw::WriterError::seal,
              "combined-seal: nth-track flush/seal failure fails finish explicitly");
        const mt::CoordinatorStatus status = f.take.status();
        check(status.phase == mt::CoordinatorPhase::failed &&
                  status.error == mt::CoordinatorError::seal &&
                  status.authorizationError == auth::TakeError::fault &&
                  status.acceptedFrames == 8 && status.committedFrames == 8 &&
                  status.multi.has_value() &&
                  status.multi->phase == MultiTrackPhase::failed &&
                  status.multi->reason == MultiTrackError::sink &&
                  !status.multi->recovered && status.multi->accepted == 8 &&
                  status.multi->committed == 8,
              "combined-seal: finish failure reports failed seal and unrecovered prefix");

        const auto expectedP = concatBytes(capturePacked(p0), capturePacked(p1));
        const auto expectedH = concatBytes(capturePacked(h0), capturePacked(h1));
        const auto expectedG = concatBytes(capturePacked(g0), capturePacked(g1));
        const auto programmeFile = readFile(f.programme.path());
        const auto hostFile = readFile(f.host.path());
        const auto guestFile = readFile(f.guest.path());
        // Both healthy sinks sealed to the requested 8-frame prefix with
        // the fwck origin; the failing sink keeps its 44-byte header
        // untouched plus exactly two written blocks and no fwck chunk.
        const auto checkGood = [&](const std::vector<std::uint8_t>& file,
                                   const std::vector<std::uint8_t>& expected,
                                   const char* message) {
            verifyWavHeaderWithOrigin(file, 2, f.kSampleRate, 8, f.kOriginFrame);
            check(file.size() == 44 + expected.size() + 24 &&
                      std::equal(expected.begin(), expected.end(), file.begin() + 44),
                  message);
        };
        const auto checkFailed = [&](const std::vector<std::uint8_t>& file,
                                     const std::vector<std::uint8_t>& expected,
                                     const char* message) {
            check(file.size() == 44 + expected.size() &&
                      readU32LE(file, 4) == 36 && readU32LE(file, 40) == 0 &&
                      std::equal(expected.begin(), expected.end(), file.begin() + 44),
                  message);
        };
        if (hostFlush) {
            checkGood(programmeFile, expectedP,
                      "combined-seal: healthy Programme stays sealed to 8 frames");
            checkFailed(hostFile, expectedH,
                        "combined-seal: flush-failed Host keeps two blocks but unpatched header");
            checkGood(guestFile, expectedG,
                      "combined-seal: healthy Guest stays sealed to 8 frames");
        } else {
            checkGood(programmeFile, expectedP,
                      "combined-seal: healthy Programme stays sealed to 8 frames");
            checkGood(hostFile, expectedH,
                      "combined-seal: healthy Host stays sealed to 8 frames");
            checkFailed(guestFile, expectedG,
                        "combined-seal: seal-failed Guest keeps two blocks but unpatched header");
        }
        const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
            return std::span<const std::uint8_t>(bytes);
        };
        const std::array<auth::TrackKind, 3> roster{
            auth::TrackKind::Programme, auth::TrackKind::Host, auth::TrackKind::Guest};
        const std::array<WavDeliveryArtifact, 3> delivered{{
            WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{731},
                                spanOf(programmeFile)},
            WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{732},
                                spanOf(hostFile)},
            WavDeliveryArtifact{auth::TrackKind::Guest, WavArtifactIdentity{733},
                                spanOf(guestFile)}}};
        const TakeReadbackManifest manifest = buildTakeReadbackManifest(
            status, CaptureSeamWavFixture::kGeneration, roster, delivered);
        check(!manifest.valid && !manifest.complete &&
                  manifest.outcome == TakeReadbackOutcome::rejected &&
                  manifest.reason == TakeManifestReason::artifacts_invalid &&
                  manifest.committedFrames == 8 && manifest.trackCount == 3,
              "combined-seal: unrecovered artifact is never accepted as a complete manifest");
        check(f.take.stop().ok && f.take.phase() == mt::CoordinatorPhase::idle,
              "combined-seal: failed take resets for recycling");
        check(readFile(f.programme.path()) == programmeFile &&
                  readFile(f.host.path()) == hostFile &&
                  readFile(f.guest.path()) == guestFile,
              "combined-seal: reset leaves all three retained files byte-for-byte unchanged");
        checkOnlyExpectedCaptureWavFiles(f.dir.path);
    }
}

// Synthetic device-free orchestration probe over the existing prepared
// objects: PreparedWavTake + callbackHandoffReady + SameClockBlockOwner
// already form the minimal prepared/ready handle consumed by the capture
// callback, so no extra wrapper type is introduced. One coherent callback
// pushes one complete synthetic block into independent disposable WAV
// sinks (zero heap allocation in the ready gate + callback push), then an
// explicit producer stop -> writer drain/ack -> real WAV readback/manifest
// closes the take. This is default-unwired R&D: no audio device, real
// clock, recording, host integration or hard-realtime guarantee is claimed.
void preparedTakeSyntheticCallbackOrchestrationProbe() {
    using namespace assembler_test;
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    const std::array<auth::TrackKind, 2> kinds{auth::TrackKind::Programme,
                                               auth::TrackKind::Host};
    TempDir dir;
    PreparedWavTakeRequest request;
    request.directory = dir.path;
    request.destination = "orchestration-probe";
    request.roster = roster;
    request.channels = 1;
    request.sampleRate = 48000;
    request.bytesPerFrame = 4;
    request.framesPerBlock = 4;
    request.originFrame = 960;
    request.capacityBlocks = 4;
    request.generation = 1;
    request.domain = ma::ClockDomain{191, true};
    auto prepared = PreparedWavTake::create(request);
    check(prepared.ok && prepared.take && prepared.owner.valid(),
          "orchestration: prepared handle validates and binds independent sinks");
    auto& handle = *prepared.take;
    check(handle.sink(auth::TrackKind::Programme) &&
              handle.sink(auth::TrackKind::Host) &&
              handle.sink(auth::TrackKind::Programme)->ok() &&
              handle.sink(auth::TrackKind::Host)->ok() &&
              handle.sink(auth::TrackKind::Programme)->path() !=
                  handle.sink(auth::TrackKind::Host)->path(),
          "orchestration: two independent disposable WAV sinks are ready");
    std::array<std::uint8_t, 16> pBytes{}, hBytes{};
    for (std::size_t i = 0; i < pBytes.size(); ++i) {
        pBytes[i] = static_cast<std::uint8_t>(0x35u + i);
        hBytes[i] = static_cast<std::uint8_t>(0xC5u + i * 5u);
    }
    const std::array<fw::block_owner::OutputBlock, 2> callbackBlock{{
        fw::block_owner::OutputBlock{auth::TrackKind::Programme,
                                     std::span<const std::uint8_t>(pBytes)},
        fw::block_owner::OutputBlock{auth::TrackKind::Host,
                                     std::span<const std::uint8_t>(hBytes)}}};
    const auto runCallback = [&] {
        if (!multitrack_control::callbackHandoffReady(
                handle.take(), handle.staging(), handle.owner(), handle.writer(),
                handle.generation(), handle.ticket(), handle.domain()))
            return false;
        return handle.owner()
            .submit(handle.ticket(), handle.domain(), callbackBlock, 0, 4)
            .committed;
    };
    g_allocationCount = 0;
    g_countAllocations = true;
    const bool callbackOk = runCallback();
    g_countAllocations = false;
    const std::size_t callbackAllocations = g_allocationCount;
    check(callbackOk && callbackAllocations == 0,
          "orchestration: handoff gate + coherent callback push allocate nothing");
    check(handle.owner().stop().ok &&
              handle.owner().status().phase == fw::block_owner::OwnerPhase::stopped &&
              handle.staging().status().phase == st::StagingPhase::draining &&
              handle.staging().status().producerQuiesced &&
              handle.staging().status().pending == 1,
          "orchestration: explicit owner stop is the real producer drain ack");
    check(handle.writer().drainAndFinish().ok &&
              handle.writer().phase() == mw::WriterPhase::finished,
          "orchestration: writer drains and acknowledges the stopped take");
    const mt::CoordinatorStatus status = handle.take().status();
    check(status.phase == mt::CoordinatorPhase::complete &&
              status.error == mt::CoordinatorError::none &&
              status.committedFrames == 4 && status.acceptedFrames == 4 &&
              status.generation == handle.generation() && status.issuer == prepared.owner.issuer,
          "orchestration: coordinator reaches terminal complete for the prepared generation");
    const auto pFile = readFile(handle.sink(auth::TrackKind::Programme)->path());
    const auto hFile = readFile(handle.sink(auth::TrackKind::Host)->path());
    verifyWavHeaderWithOrigin(pFile, 1, 48000, 4, 960);
    verifyWavHeaderWithOrigin(hFile, 1, 48000, 4, 960);
    check(std::vector<std::uint8_t>(pFile.begin() + 44, pFile.begin() + 44 + 16) ==
                  std::vector<std::uint8_t>(pBytes.begin(), pBytes.end()) &&
              std::vector<std::uint8_t>(hFile.begin() + 44, hFile.begin() + 44 + 16) ==
                  std::vector<std::uint8_t>(hBytes.begin(), hBytes.end()),
          "orchestration: each independent WAV carries only its own callback track");
    const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
        return std::span<const std::uint8_t>(bytes);
    };
    const std::array<WavDeliveryArtifact, 2> artifacts{{
        WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{1401}, spanOf(pFile),
                            prepared.owner},
        WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{1402}, spanOf(hFile),
                            prepared.owner}}};
    const TakeReadbackManifest manifest =
        buildTakeReadbackManifest(status, prepared.owner, kinds, artifacts);
    check(manifest.valid && manifest.complete &&
              manifest.outcome == TakeReadbackOutcome::complete &&
              manifest.reason == TakeManifestReason::none &&
              manifest.issuer == prepared.owner.issuer &&
              manifest.generation == prepared.owner.generation &&
              manifest.committedFrames == 4 && manifest.acceptedFrames == 4,
          "orchestration: owner-bound real WAV readback completes the orchestration probe");
    checkOnlyExpectedWavFiles(dir.path);
}

void preparedWavTakePreprovisionsAndRollsBackFailedCreation() {
    using namespace assembler_test;
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    TempDir dir;
    const auto directoryEmpty = [&] {
        std::size_t count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(dir.path)) {
            (void)entry;
            ++count;
        }
        return count == 0;
    };
    PreparedWavTakeRequest request;
    request.directory = dir.path;
    request.destination = "prepared-wav-take";
    request.roster = roster;
    request.channels = 1;
    request.sampleRate = 48000;
    request.bytesPerFrame = 4;
    request.framesPerBlock = 4;
    request.originFrame = 480;
    request.capacityBlocks = 4;
    request.generation = 1;
    request.domain = ma::ClockDomain{101, true};

    // Invalid geometry and roster constraints are rejected before any
    // disposable sink exists, so the caller directory stays empty.
    PreparedWavTakeRequest badGeometry = request;
    badGeometry.bytesPerFrame = 8; // mono sink writes 4 bytes per frame.
    const auto geometry = PreparedWavTake::create(badGeometry);
    check(!geometry.ok && !geometry.take &&
              geometry.error == PreparedTakeError::invalid_parameters &&
              preparedTakeErrorName(geometry.error) == "invalid_parameters" && directoryEmpty(),
          "prepared-wav: geometry constraint fails before creating any file");
    const std::array<auth::TakeTrack, 2> duplicateRoster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme)};
    PreparedWavTakeRequest badRoster = request;
    badRoster.roster = duplicateRoster;
    const auto duplicate = PreparedWavTake::create(badRoster);
    check(!duplicate.ok && !duplicate.take &&
              duplicate.error == PreparedTakeError::invalid_parameters && directoryEmpty(),
          "prepared-wav: duplicate roster fails before creating any file");
    PreparedWavTakeRequest badDestination = request;
    badDestination.destination = "../escape";
    const auto destination = PreparedWavTake::create(badDestination);
    check(!destination.ok && !destination.take &&
              destination.error == PreparedTakeError::destination_rejected &&
              preparedTakeErrorName(destination.error) == "destination_rejected" &&
              directoryEmpty(),
          "prepared-wav: unsafe destination is classified before creating any file");

    // A pre-existing file is never overwritten, removed or counted as
    // this attempt's artifact; only the earlier Programme file created
    // by this failed attempt is rolled back.
    const std::vector<std::uint8_t> sentinel{'K', 'E', 'E', 'P'};
    {
        std::ofstream existing(dir.path / "host.wav", std::ios::binary);
        check(existing.good(), "prepared-wav: create pre-existing sentinel file");
        existing.write(reinterpret_cast<const char*>(sentinel.data()),
                       static_cast<std::streamsize>(sentinel.size()));
    }
    const auto collision = PreparedWavTake::create(request);
    check(!collision.ok && !collision.take &&
              collision.error == PreparedTakeError::sink_create_failed &&
              collision.trackIndex == 1 && collision.filesCleaned &&
              !std::filesystem::exists(dir.path / "programme.wav") &&
              readFile(dir.path / "host.wav") == sentinel,
          "prepared-wav: sink open failure rolls back only created files and preserves sentinel");
    std::error_code removeError;
    std::filesystem::remove(dir.path / "host.wav", removeError);
    check(!removeError && directoryEmpty(), "prepared-wav: rollback leaves a clean directory");

    auto created = PreparedWavTake::create(request);
    check(created.ok && created.take &&
              created.error == PreparedTakeError::none &&
              created.take->generation() == 1 &&
              created.take->originFrame() == request.originFrame &&
              created.take->roster().size() == 2 &&
              created.take->sinkCount() == 2 &&
              created.take->sink(auth::TrackKind::Programme) &&
              created.take->sink(auth::TrackKind::Host) &&
              created.take->sink(auth::TrackKind::Guest) == nullptr &&
              created.take->owner().status().phase == fw::block_owner::OwnerPhase::open &&
              created.take->take().phase() == mt::CoordinatorPhase::running &&
              created.take->staging().status().phase == st::StagingPhase::open &&
              created.take->sink(auth::TrackKind::Programme)->path() ==
                  dir.path / "programme.wav" &&
              created.take->sink(auth::TrackKind::Host)->path() == dir.path / "host.wav",
          "prepared-wav: accepted preparation publishes only the fully bound take and sinks");
    check(multitrack_control::callbackHandoffReady(
              created.take->take(), created.take->staging(), created.take->owner(),
              created.take->writer(), created.take->generation(), created.take->ticket(),
              created.take->domain()) &&
              !multitrack_control::callbackHandoffReady(
                  created.take->take(), created.take->staging(), created.take->owner(),
                  created.take->writer(), created.take->generation() + 1,
                  created.take->ticket(), created.take->domain()) &&
              !multitrack_control::callbackHandoffReady(
                  created.take->take(), created.take->staging(), created.take->owner(),
                  created.take->writer(), created.take->generation(),
                  created.take->ticket(), ma::ClockDomain{202, false}),
          "prepared-wav: handoff is refused before every allocation/identity state matches");
#ifndef _WIN32
    {
        std::error_code ec;
        const auto programmePerms =
            std::filesystem::status(dir.path / "programme.wav", ec).permissions();
        check(!ec && (programmePerms & std::filesystem::perms::mask) ==
                        (std::filesystem::perms::owner_read |
                         std::filesystem::perms::owner_write),
              "prepared-wav: handoff-time artifact permissions remain owner-only");
    }
#endif

    std::array<std::uint8_t, 4 * 4> programmeBytes{};
    std::array<std::uint8_t, 4 * 4> hostBytes{};
    for (std::size_t i = 0; i < programmeBytes.size(); ++i) {
        programmeBytes[i] = static_cast<std::uint8_t>(0x31u + i);
        hostBytes[i] = static_cast<std::uint8_t>(0xA1u + i * 3u);
    }
    const std::array<fw::block_owner::OutputBlock, 2> outputs{{
        fw::block_owner::OutputBlock{auth::TrackKind::Programme,
                                     std::span<const std::uint8_t>(programmeBytes)},
        fw::block_owner::OutputBlock{auth::TrackKind::Host,
                                     std::span<const std::uint8_t>(hostBytes)}}};
    const auto submitted = created.take->owner().submit(
        created.take->ticket(), created.take->domain(), outputs, 0, 4);
    check(submitted.ok && submitted.committed &&
              created.take->writer().pumpOnce().hadBlock &&
              created.take->owner().stop().ok &&
              created.take->writer().drainAndFinish().ok &&
              created.take->take().status().phase == mt::CoordinatorPhase::complete &&
              created.take->take().status().committedFrames == 4,
          "prepared-wav: the prepared take drives one complete synthetic block");
    const auto programmeFile = readFile(dir.path / "programme.wav");
    const auto hostFile = readFile(dir.path / "host.wav");
    verifyWavHeaderWithOrigin(programmeFile, 1, 48000, 4, 480);
    verifyWavHeaderWithOrigin(hostFile, 1, 48000, 4, 480);
    check(std::vector<std::uint8_t>(programmeFile.begin() + 44,
                                    programmeFile.begin() + 44 +
                                        static_cast<std::ptrdiff_t>(programmeBytes.size())) ==
                  std::vector<std::uint8_t>(programmeBytes.begin(), programmeBytes.end()) &&
              std::vector<std::uint8_t>(hostFile.begin() + 44,
                                        hostFile.begin() + 44 +
                                            static_cast<std::ptrdiff_t>(hostBytes.size())) ==
                  std::vector<std::uint8_t>(hostBytes.begin(), hostBytes.end()),
          "prepared-wav: sealed files contain only their own ordered synthetic track");
    checkOnlyExpectedWavFiles(dir.path);
}

void captureRelativeOffsetMapsToNearMaxWavOriginReadback() {
    using namespace assembler_test;
    constexpr std::uint32_t kBytesPerFrame = 8; // stereo float32
    constexpr std::uint32_t kFrames = 4;
    constexpr std::uint32_t kOrigin = 0xFFFFFFFCu; // +4 reaches exclusive 2^32
    constexpr char kDestination[] = "capture-origin-near-max";
    TempDir dir;
    DisposableWavSink programme(dir.path, "programme.wav", 2, 48000);
    DisposableWavSink host(dir.path, "host.wav", 2, 48000);
    check(programme.ok() && host.ok(),
          "origin-map-wav: two disposable stereo sinks created");
    programme.setOriginFrame(kOrigin);
    host.setOriginFrame(kOrigin);
    mt::MultiTrackTakeCoordinator take(kBytesPerFrame);
    st::MultiTrackStaging staging(4, 2, kBytesPerFrame, kFrames);
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    const std::array<mt::SinkBinding, 2> bindings{{
        mt::SinkBinding{auth::TrackKind::Programme, &programme},
        mt::SinkBinding{auth::TrackKind::Host, &host}}};
    const ma::ClockDomain domain{41, true}; // Caller assertion only.
    ma::SameClockStemAssembler assembler(staging, take, kBytesPerFrame, kFrames);
    fw::test::SameClockSyntheticBlockProducer producer(assembler);
    mw::StagingWriterAdapter writer(staging, take);
    check(take.arm(auth::ArmRequest{auth::TakeSource::LocalForeground, true, roster,
                                    kDestination, 1})
              .ok,
          "origin-map-wav: reviewed two-track take arms");
    check(take.bindSinks(bindings, kDestination, 1).ok,
          "origin-map-wav: ordered sinks bind in plan order");
    const auto [beginResult, ticketOpt] = take.begin(1);
    check(beginResult.ok && ticketOpt.has_value(),
          "origin-map-wav: begin issues ticket");
    const auth::TakeTicket ticket = *ticketOpt;
    check(staging.start(1, ticket), "origin-map-wav: staging starts");
    check(producer.bind(1, ticket, domain, roster),
          "origin-map-wav: producer binds caller-asserted domain and ordered roster");
    check(producer.setOriginFrame(kOrigin),
          "origin-map-wav: producer declares the WAV fwck origin anchor");
    check(writer.bind(ticket), "origin-map-wav: writer binds");

    const CaptureFrameMapping firstMap =
        mapCaptureRelativeFrameRange(kOrigin, 0, kFrames);
    check(firstMap.ok && firstMap.error == CaptureFrameMapError::none &&
              firstMap.absoluteFirstFrame == kOrigin &&
              firstMap.absoluteEndFrame == 0x100000000ULL,
          "origin-map-wav: relative block 0 maps to a 64-bit exclusive end at 2^32");

    const CaptureFrames p0 = captureFrames(auth::TrackKind::Programme, 0);
    const CaptureFrames h0 = captureFrames(auth::TrackKind::Host, 0);
    const CaptureFrames p1 = captureFrames(auth::TrackKind::Programme, 4);
    const CaptureFrames h1 = captureFrames(auth::TrackKind::Host, 4);
    const std::array<fw::test::CaptureTrackBlock, 2> batch0{{
        fw::test::CaptureTrackBlock{auth::TrackKind::Programme, p0},
        fw::test::CaptureTrackBlock{auth::TrackKind::Host, h0}}};
    const std::array<fw::test::CaptureTrackBlock, 2> batch1{{
        fw::test::CaptureTrackBlock{auth::TrackKind::Programme, p1},
        fw::test::CaptureTrackBlock{auth::TrackKind::Host, h1}}};
    const auto pushed0 = producer.pushBlock(ticket, domain, batch0, 0, kFrames);
    check(pushed0.ok && pushed0.committed && writer.pumpOnce().ok,
          "origin-map-wav: block 0 commits and writes to both WAV sinks");

    const auto expectedP0 = capturePacked(p0);
    const auto expectedH0 = capturePacked(h0);
    check(programme.writtenFrames() == kFrames && host.writtenFrames() == kFrames &&
              programme.writtenBytes() == kFrames * kBytesPerFrame &&
              host.writtenBytes() == kFrames * kBytesPerFrame,
          "origin-map-wav: block 0 writes exactly one stereo block to each sink");

    const CaptureFrameMapping nextMap =
        mapCaptureRelativeFrameRange(kOrigin, kFrames, kFrames);
    check(!nextMap.ok && nextMap.error == CaptureFrameMapError::absolute_overflow,
          "origin-map-wav: relative block 1 would overflow the uint32 frame space");
    const auto rejected = producer.pushBlock(ticket, domain, batch1, kFrames, kFrames);
    check(!rejected.ok && !rejected.committed &&
              rejected.error == CaptureBlockError::absolute_range_overflow &&
              producer.phase() == fw::test::CaptureProducerPhase::open &&
              producer.expectedFirstFrame() == kFrames,
          "origin-map-wav: boundary overflow is rejected without consuming block 1");
    check(assembler.status().phase == ma::AssemblerPhase::open &&
              assembler.status().presentTracks == 0 &&
              assembler.status().expectedFirstFrame == kFrames &&
              staging.status().phase == st::StagingPhase::open &&
              staging.status().pending == 0 && staging.status().enqueued == 1 &&
              staging.status().nextFrame == kFrames &&
              programme.writtenFrames() == kFrames && host.writtenFrames() == kFrames,
          "origin-map-wav: rejected boundary block leaves staging and WAV writes untouched");

    check(producer.stop().ok && writer.drainAndFinish().ok &&
              writer.phase() == mw::WriterPhase::finished,
          "origin-map-wav: committed prefix stops, drains and finishes");
    const mt::CoordinatorStatus status = take.status();
    check(status.phase == mt::CoordinatorPhase::complete &&
              status.error == mt::CoordinatorError::none &&
              status.acceptedFrames == kFrames && status.committedFrames == kFrames,
          "origin-map-wav: coordinator completes only the 4-frame prefix");
    const auto pFile = readFile(programme.path());
    const auto hFile = readFile(host.path());
    verifyWavHeaderWithOrigin(pFile, 2, 48000, kFrames, kOrigin);
    verifyWavHeaderWithOrigin(hFile, 2, 48000, kFrames, kOrigin);
    check(pFile.size() == 44 + expectedP0.size() + 24 &&
              hFile.size() == 44 + expectedH0.size() + 24 &&
              std::equal(expectedP0.begin(), expectedP0.end(), pFile.begin() + 44) &&
              std::equal(expectedH0.begin(), expectedH0.end(), hFile.begin() + 44),
          "origin-map-wav: sealed files carry only the exact first-block payloads");
    const std::array<std::span<const std::uint8_t>, 2> delivered{
        std::span<const std::uint8_t>(pFile), std::span<const std::uint8_t>(hFile)};
    const WavDeliveryResult delivery = validateWavDelivery(delivered);
    check(delivery.ok && delivery.error == WavDeliveryError::none &&
              delivery.info.channels == 2 && delivery.info.bytesPerFrame == kBytesPerFrame &&
              delivery.info.originFrame == kOrigin &&
              delivery.info.committedFrames == kFrames &&
              delivery.info.metadataRangeStart == kOrigin &&
              delivery.info.metadataRangeEnd == 0x100000000ULL,
          "origin-map-wav: sealed readback keeps the exact near-max absolute interval");
    const WavSampleResult samples = validateWavSampleIntegrity(delivered);
    check(samples.ok && samples.error == WavSampleError::none &&
              samples.scannedTracks == 2 && samples.scannedFrames == 2 * kFrames,
          "origin-map-wav: tiny synthetic WAV sample scan accepts the sealed prefix");
    const std::array<auth::TrackKind, 2> expectedRoster{
        auth::TrackKind::Programme, auth::TrackKind::Host};
    const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
        return std::span<const std::uint8_t>(bytes);
    };
    const std::array<WavDeliveryArtifact, 2> artifacts{{
        WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{801}, spanOf(pFile)},
        WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{802}, spanOf(hFile)}}};
    const TakeReadbackResult readback =
        validateTakeReadback(status, expectedRoster, artifacts);
    check(readback.outcome == TakeReadbackOutcome::complete && readback.complete &&
              readback.artifactsValid && readback.error == TakeReadbackError::none &&
              readback.delivery.info.originFrame == kOrigin &&
              readback.delivery.info.metadataRangeEnd == 0x100000000ULL,
          "origin-map-wav: existing tiny synthetic take readback accepts the prefix");
    checkOnlyExpectedWavFiles(dir.path);
}

// Common block sizes through the real capture producer -> assembler ->
// bounded staging -> writer -> coordinator -> disposable WAV path, with
// an fwck origin placed so the two committed blocks end exactly at the
// 64-bit exclusive 2^32 frame boundary. A block past that boundary is
// rejected explicitly and the same block retried with the same stable
// rejection; a wrong/old take token cannot attach to the newer take.
void variedBlockSizesNearMaxOriginSealAndRejectOldToken() {
    using namespace assembler_test;
    constexpr std::uint32_t kBytesPerFrame = 8;
    constexpr std::uint32_t kSampleRate = 48000;
    static_assert(kBytesPerFrame == CaptureSeamWavFixture::kBytesPerFrame,
                  "varied-block fixture matches stereo flight format");
    const std::array<auth::TrackKind, 2> kinds{auth::TrackKind::Programme,
                                               auth::TrackKind::Host};
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    const ma::ClockDomain domain{51, true};
    const auth::TakeTicket noPrevious{};
    auth::TakeTicket previousTicket = noPrevious;
    bool hasPrevious = false;
    for (const std::uint32_t blockFrames : {1u, 3u, 48u, 480u, 4096u}) {
        const std::string suffix = std::to_string(blockFrames);
        const std::string destination = "varied-block-" + suffix;
        TempDir dir;
        DisposableWavSink programme(dir.path, "programme.wav", 2, kSampleRate);
        DisposableWavSink host(dir.path, "host.wav", 2, kSampleRate);
        check(programme.ok() && host.ok(), "varied-block: disposable stereo sinks created");
        const std::uint32_t totalFrames = 2 * blockFrames;
        const std::uint32_t origin = 0xFFFFFFFFu - totalFrames + 1u;
        check(static_cast<std::uint64_t>(origin) + totalFrames == 0x100000000ULL,
              "varied-block: fixture origin ends exactly at exclusive 2^32");
        programme.setOriginFrame(origin);
        host.setOriginFrame(origin);
        mt::MultiTrackTakeCoordinator take(kBytesPerFrame);
        st::MultiTrackStaging staging(4, 2, kBytesPerFrame, blockFrames);
        check(take.arm(auth::ArmRequest{auth::TakeSource::LocalForeground, true, roster,
                                        destination, 1})
                  .ok,
              "varied-block: reviewed take arms");
        const std::array<mt::SinkBinding, 2> bindings{{
            mt::SinkBinding{auth::TrackKind::Programme, &programme},
            mt::SinkBinding{auth::TrackKind::Host, &host}}};
        check(take.bindSinks(bindings, destination, 1).ok,
              "varied-block: ordered sinks bind");
        const auto [beginResult, ticketOpt] = take.begin(1);
        check(beginResult.ok && ticketOpt.has_value(), "varied-block: begin issues ticket");
        const auth::TakeTicket ticket = *ticketOpt;
        check(staging.start(1, ticket), "varied-block: staging starts");
        ma::SameClockStemAssembler assembler(staging, take, kBytesPerFrame, blockFrames);
        fw::test::SameClockSyntheticBlockProducer producer(assembler);
        mw::StagingWriterAdapter writer(staging, take);
        check(producer.bind(1, ticket, domain, roster),
              "varied-block: producer binds exact plan and block size");
        check(producer.framesPerBlock() == blockFrames,
              "varied-block: producer exposes the varied fixed period");
        check(producer.setOriginFrame(origin), "varied-block: producer declares near-max origin");

        std::vector<Frame> pFrames(blockFrames), hFrames(blockFrames);
        const auto fill = [&](std::vector<Frame>& frames, float base, std::uint32_t first) {
            for (std::uint32_t i = 0; i < blockFrames; ++i) {
                const float t = static_cast<float>(first + i);
                frames[i] = Frame{base + 0.001f * t, -base * 0.5f - 0.002f * t};
            }
        };
        fill(pFrames, 0.17f, 0);
        fill(hFrames, -0.29f, 0);
        const std::array<fw::test::CaptureTrackBlock, 2> batch0{{
            {auth::TrackKind::Programme, std::span<const Frame>(pFrames)},
            {auth::TrackKind::Host, std::span<const Frame>(hFrames)}}};

        if (hasPrevious) {
            const auto oldPush = producer.pushBlock(previousTicket, domain, batch0, 0,
                                                    blockFrames);
            const auto oldBind = writer.bind(previousTicket);
            check(!oldPush.ok && !oldPush.committed &&
                      oldPush.error == fw::test::CaptureBlockError::stale_ticket,
                  "varied-block: previous take token cannot push into the new take");
            check(!oldBind && writer.error() == mw::WriterError::stale_ticket &&
                      writer.phase() == mw::WriterPhase::idle,
                  "varied-block: previous take token cannot bind the new writer");
            check(producer.phase() == fw::test::CaptureProducerPhase::open &&
                      producer.expectedFirstFrame() == 0 &&
                      staging.status().enqueued == 0 && staging.status().pending == 0 &&
                      programme.writtenFrames() == 0 && host.writtenFrames() == 0,
                  "varied-block: old token attempts leave the new take untouched");
        } else {
            // A wrong serial on the current take is rejected without
            // consuming the block, so the same block retries cleanly.
            auth::TakeTicket wrongTicket = ticket;
            ++wrongTicket.serial;
            const auto rejected = producer.pushBlock(wrongTicket, domain, batch0, 0,
                                                     blockFrames);
            check(!rejected.ok && !rejected.committed &&
                      rejected.error == fw::test::CaptureBlockError::stale_ticket &&
                      producer.phase() == fw::test::CaptureProducerPhase::open &&
                      producer.expectedFirstFrame() == 0 &&
                      staging.status().enqueued == 0 && programme.writtenFrames() == 0,
                  "varied-block: wrong ticket is rejected without consuming the block");
        }
        check(writer.bind(ticket), "varied-block: writer binds the current take");
        const auto first = producer.pushBlock(ticket, domain, batch0, 0, blockFrames);
        check(first.ok && first.committed && writer.pumpOnce().hadBlock,
              "varied-block: retried block 0 commits and writes");
        const auto expectedP0 = [&] {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(blockFrames) *
                                            kBytesPerFrame);
            const auto packed = fw::test::packStereoFloat32LE(pFrames, bytes);
            check(packed.ok && packed.packedBytes == bytes.size(),
                  "varied-block: block 0 expected pack succeeds");
            return bytes;
        }();
        const auto expectedH0 = [&] {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(blockFrames) *
                                            kBytesPerFrame);
            const auto packed = fw::test::packStereoFloat32LE(hFrames, bytes);
            check(packed.ok && packed.packedBytes == bytes.size(),
                  "varied-block: block 1 expected pack succeeds");
            return bytes;
        }();

        fill(pFrames, 0.41f, blockFrames);
        fill(hFrames, -0.53f, blockFrames);
        const std::array<fw::test::CaptureTrackBlock, 2> batch1{{
            {auth::TrackKind::Programme, std::span<const Frame>(pFrames)},
            {auth::TrackKind::Host, std::span<const Frame>(hFrames)}}};
        const auto second = producer.pushBlock(ticket, domain, batch1, blockFrames,
                                               blockFrames);
        check(second.ok && second.committed && writer.pumpOnce().hadBlock,
              "varied-block: block 1 commits and writes at the varied period");
        const auto expectedP1 = [&] {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(blockFrames) *
                                            kBytesPerFrame);
            const auto packed = fw::test::packStereoFloat32LE(pFrames, bytes);
            check(packed.ok && packed.packedBytes == bytes.size(),
                  "varied-block: block 1 expected pack succeeds");
            return bytes;
        }();
        const auto expectedH1 = [&] {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(blockFrames) *
                                            kBytesPerFrame);
            const auto packed = fw::test::packStereoFloat32LE(hFrames, bytes);
            check(packed.ok && packed.packedBytes == bytes.size(),
                  "varied-block: block 1 expected pack succeeds");
            return bytes;
        }();

        const auto beforeBoundary = staging.status();
        const auto beyond = producer.pushBlock(ticket, domain, batch1, totalFrames,
                                               blockFrames);
        const auto beyondAgain = producer.pushBlock(ticket, domain, batch1, totalFrames,
                                                    blockFrames);
        check(!beyond.ok && !beyond.committed &&
                  beyond.error == fw::test::CaptureBlockError::absolute_range_overflow &&
                  !beyondAgain.ok && !beyondAgain.committed &&
                  beyondAgain.error == fw::test::CaptureBlockError::absolute_range_overflow,
              "varied-block: boundary overflow rejects the same block deterministically");
        const auto afterBoundary = staging.status();
        check(producer.phase() == fw::test::CaptureProducerPhase::open &&
                  producer.expectedFirstFrame() == totalFrames &&
                  afterBoundary.phase == beforeBoundary.phase &&
                  afterBoundary.pending == beforeBoundary.pending &&
                  afterBoundary.enqueued == beforeBoundary.enqueued &&
                  afterBoundary.nextFrame == beforeBoundary.nextFrame &&
                  afterBoundary.overflowCount == 0 &&
                  programme.writtenFrames() == totalFrames &&
                  host.writtenFrames() == totalFrames,
              "varied-block: boundary rejection consumes no block or writes");

        check(producer.stop().ok && writer.drainAndFinish().ok &&
                  writer.phase() == mw::WriterPhase::finished,
              "varied-block: stop seals the exact committed two-block prefix");
        const mt::CoordinatorStatus status = take.status();
        check(status.phase == mt::CoordinatorPhase::complete &&
                  status.error == mt::CoordinatorError::none &&
                  status.acceptedFrames == totalFrames &&
                  status.committedFrames == totalFrames &&
                  status.multi.has_value() && status.multi->recovered,
              "varied-block: coordinator completes only the in-range prefix");
        const auto pFile = readFile(programme.path());
        const auto hFile = readFile(host.path());
        verifyWavHeaderWithOrigin(pFile, 2, kSampleRate, totalFrames, origin);
        verifyWavHeaderWithOrigin(hFile, 2, kSampleRate, totalFrames, origin);
        const auto pExpected = concatBytes(expectedP0, expectedP1);
        const auto hExpected = concatBytes(expectedH0, expectedH1);
        check(pFile.size() == 44 + pExpected.size() + 24 &&
                  hFile.size() == 44 + hExpected.size() + 24 &&
                  std::equal(pExpected.begin(), pExpected.end(), pFile.begin() + 44) &&
                  std::equal(hExpected.begin(), hExpected.end(), hFile.begin() + 44),
              "varied-block: sealed WAV data reads back byte-exact at every block size");
        const std::array<std::span<const std::uint8_t>, 2> delivered{
            std::span<const std::uint8_t>(pFile), std::span<const std::uint8_t>(hFile)};
        const WavDeliveryResult delivery = validateWavDelivery(delivered);
        check(delivery.ok && delivery.error == WavDeliveryError::none &&
                  delivery.info.originFrame == origin &&
                  delivery.info.committedFrames == totalFrames &&
                  delivery.info.metadataRangeStart == origin &&
                  delivery.info.metadataRangeEnd == 0x100000000ULL,
              "varied-block: 64-bit metadata interval matches the near-max origin");
        const WavSampleResult samples = validateWavSampleIntegrity(delivered);
        check(samples.ok && samples.error == WavSampleError::none &&
                  samples.scannedTracks == 2 &&
                  samples.scannedFrames == 2u * totalFrames,
              "varied-block: sample integrity scans both tiny WAV files");
        const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
            return std::span<const std::uint8_t>(bytes);
        };
        const std::array<WavDeliveryArtifact, 2> artifacts{{
            WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{951},
                                spanOf(pFile)},
            WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{952},
                                spanOf(hFile)}}};
        const TakeReadbackResult readback =
            validateTakeReadback(status, std::span<const auth::TrackKind>(kinds), artifacts);
        check(readback.outcome == TakeReadbackOutcome::complete && readback.complete &&
                  readback.artifactsValid && readback.error == TakeReadbackError::none &&
                  readback.committedFrames == totalFrames,
              "varied-block: joint take readback stays complete");
        checkOnlyExpectedWavFiles(dir.path);
        previousTicket = ticket;
        hasPrevious = true;
    }
}

void preparedTakeManifestRequiresSameOwnerGenerationAndLayout() {
    using namespace assembler_test;
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    const std::array<auth::TrackKind, 2> kinds{auth::TrackKind::Programme,
                                               auth::TrackKind::Host};
    const std::array<std::uint8_t, 16> programmeBlock{
        0x11, 0x12, 0x13, 0x14, 0x21, 0x22, 0x23, 0x24,
        0x31, 0x32, 0x33, 0x34, 0x41, 0x42, 0x43, 0x44};
    const std::array<std::uint8_t, 16> hostBlock{
        0xA1, 0xA2, 0xA3, 0xA4, 0xB1, 0xB2, 0xB3, 0xB4,
        0xC1, 0xC2, 0xC3, 0xC4, 0xD1, 0xD2, 0xD3, 0xD4};
    const auto createAndComplete = [&](const std::filesystem::path& path) {
        PreparedWavTakeRequest request;
        request.directory = path;
        request.destination = "prepared-owner-layout";
        request.roster = roster;
        request.channels = 1;
        request.sampleRate = 48000;
        request.bytesPerFrame = 4;
        request.framesPerBlock = 4;
        request.originFrame = 640;
        request.capacityBlocks = 4;
        request.generation = 1;
        request.domain = ma::ClockDomain{141, true};
        auto created = PreparedWavTake::create(request);
        check(created.ok && created.take && created.owner.valid() &&
                  created.owner == created.take->identity() &&
                  created.owner.generation == request.generation &&
                  created.owner.issuer == created.take->take().issuer() &&
                  created.take->sink(auth::TrackKind::Programme)->ok() &&
                  created.take->sink(auth::TrackKind::Host)->ok() &&
                  created.take->sink(auth::TrackKind::Programme)->writtenFrames() == 0 &&
                  created.take->sink(auth::TrackKind::Host)->writtenFrames() == 0,
              "manifest-owner: prepared result carries its owner identity and ready sinks");
        const std::array<fw::block_owner::OutputBlock, 2> outputs{{
            fw::block_owner::OutputBlock{auth::TrackKind::Programme,
                                         std::span<const std::uint8_t>(programmeBlock)},
            fw::block_owner::OutputBlock{auth::TrackKind::Host,
                                         std::span<const std::uint8_t>(hostBlock)}}};
        check(created.take->owner().submit(created.take->ticket(), created.take->domain(),
                                           outputs, 0, 4).committed &&
                  created.take->writer().pumpOnce().hadBlock &&
                  created.take->owner().stop().ok &&
                  created.take->writer().drainAndFinish().ok &&
                  created.take->take().status().phase == mt::CoordinatorPhase::complete,
              "manifest-owner: prepared take completes one same-layout block");
        return created;
    };

    TempDir firstDir;
    TempDir secondDir;
    auto first = createAndComplete(firstDir.path);
    auto second = createAndComplete(secondDir.path);
    check(first.owner.issuer != second.owner.issuer &&
              first.owner.generation == second.owner.generation,
          "manifest-owner: independent takes have distinct owner ids with the same layout");

    const auto firstProgramme = readFile(first.take->sink(auth::TrackKind::Programme)->path());
    const auto firstHost = readFile(first.take->sink(auth::TrackKind::Host)->path());
    const auto secondProgramme = readFile(second.take->sink(auth::TrackKind::Programme)->path());
    const auto secondHost = readFile(second.take->sink(auth::TrackKind::Host)->path());
    check(firstProgramme == secondProgramme && firstHost == secondHost,
          "manifest-owner: same layout and payload produce identical artifact bytes");
    const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
        return std::span<const std::uint8_t>(bytes);
    };
    const std::array<WavDeliveryArtifact, 2> oldArtifacts{{
        WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{1201},
                            spanOf(firstProgramme), first.owner},
        WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{1202},
                            spanOf(firstHost), first.owner}}};
    const mt::CoordinatorStatus secondStatus = second.take->take().status();
    const TakeReadbackManifest unbound =
        buildTakeReadbackManifest(secondStatus, second.owner, kinds, oldArtifacts);
    check(!unbound.valid && !unbound.complete &&
              unbound.outcome == TakeReadbackOutcome::rejected &&
              unbound.error == TakeReadbackError::owner_mismatch &&
              unbound.reason == TakeManifestReason::owner_mismatch &&
              takeManifestReasonName(unbound.reason) == "owner_mismatch",
          "manifest-owner: old take artifacts cannot be synthesized into the new take manifest");
    const TakeReadbackManifest wrongStatusOwner =
        buildTakeReadbackManifest(secondStatus, first.owner, kinds, oldArtifacts);
    check(!wrongStatusOwner.valid && !wrongStatusOwner.complete &&
              wrongStatusOwner.error == TakeReadbackError::owner_mismatch &&
              wrongStatusOwner.reason == TakeManifestReason::owner_mismatch,
          "manifest-owner: coordinator status owner must match the prepared owner result");
    const mt::CoordinatorStatus secondAfterReject = second.take->take().status();
    check(secondAfterReject.phase == secondStatus.phase &&
              secondAfterReject.error == secondStatus.error &&
              secondAfterReject.acceptedFrames == secondStatus.acceptedFrames &&
              secondAfterReject.committedFrames == secondStatus.committedFrames &&
              secondAfterReject.boundDestination == secondStatus.boundDestination &&
              secondAfterReject.boundTrackCount == secondStatus.boundTrackCount &&
              secondAfterReject.ticket == secondStatus.ticket &&
              second.take->sink(auth::TrackKind::Programme)->ok() &&
              second.take->sink(auth::TrackKind::Host)->ok(),
          "manifest-owner: rejected stale readback leaves current take state and sinks unchanged");
    const std::array<WavDeliveryArtifact, 2> newArtifacts{{
        WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{1203},
                            spanOf(secondProgramme), second.owner},
        WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{1204},
                            spanOf(secondHost), second.owner}}};
    const TakeReadbackManifest good =
        buildTakeReadbackManifest(secondStatus, second.owner, kinds, newArtifacts);
    check(good.valid && good.complete && good.reason == TakeManifestReason::none &&
              good.issuer == second.owner.issuer &&
              good.generation == second.owner.generation,
          "manifest-owner: same-generation bound manifest accepts its own real readback");
    check(readFile(first.take->sink(auth::TrackKind::Programme)->path()) == firstProgramme &&
              readFile(first.take->sink(auth::TrackKind::Host)->path()) == firstHost &&
              readFile(second.take->sink(auth::TrackKind::Programme)->path()) == secondProgramme &&
              readFile(second.take->sink(auth::TrackKind::Host)->path()) == secondHost,
          "manifest-owner: rejected cross-generation manifest leaves old and new artifacts unchanged");
}

void fileFinalizationFaultsAreTerminalAndPreserveExistingArtifacts() {
    using namespace assembler_test;
    const auto payload = sinePayload(0, 2, 440.0, 48000);
    TempDir dir;
    const std::vector<std::uint8_t> oldArtifact{'O', 'L', 'D', '-', 'K', 'E', 'E', 'P'};
    {
        std::ofstream existing(dir.path / "existing.wav", std::ios::binary);
        check(existing.good(), "file-fault: create pre-existing artifact");
        existing.write(reinterpret_cast<const char*>(oldArtifact.data()),
                       static_cast<std::streamsize>(oldArtifact.size()));
    }
    // A rejected overshoot is not a finalization attempt: it leaves the
    // stream/header intact and a corrected seal still succeeds, while a
    // second successful finalization and an append-after-seal are refused.
    {
        DisposableWavSink sink(dir.path, "recover.wav", 1, 48000);
        check(sink.ok(), "file-fault: recoverable sink created");
        sink.setOriginFrame(33);
        check(sink.append(payload, 0), "file-fault: append two frames");
        check(!sink.seal(3), "file-fault: overshoot seal rejected");
        check(sink.writtenFrames() == 2, "file-fault: overshoot leaves written count");
        check(sink.seal(2), "file-fault: corrected seal succeeds after rejected overshoot");
        const auto sealedFile = readFile(sink.path());
        verifyWavHeaderWithOrigin(sealedFile, 1, 48000, 2, 33);
        check(!sink.seal(2), "file-fault: repeated finalization refused");
        check(!sink.append(payload, 2), "file-fault: append after seal refused");
        check(readFile(sink.path()) == sealedFile,
              "file-fault: repeated finalization leaves sealed bytes unchanged");
    }
    // Flush, close, seal and partial-patch failures each leave the
    // original data length, an unpatched placeholder header and no fwck
    // chunk; retrying the same sink cannot later claim completion.
    for (int mode = 0; mode < 4; ++mode) {
        const char* name = mode == 0 ? "flush.wav"
                          : mode == 1 ? "close.wav"
                          : mode == 2 ? "seal.wav"
                                      : "patch.wav";
        DisposableWavSink sink(dir.path, name, 1, 48000);
        check(sink.ok(), "file-fault: faulted sink created");
        sink.setOriginFrame(77);
        check(sink.append(payload, 0), "file-fault: faulted sink append");
        if (mode == 0) sink.setFailFlush(true);
        if (mode == 1) sink.setFailClose(true);
        if (mode == 2) sink.setFailSeal(true);
        if (mode == 3) sink.setFailPatch(true);
        check(!sink.seal(2), "file-fault: injected finalization failure reported");
        const auto failedFile = readFile(sink.path());
        check(failedFile.size() == 44 + payload.size(),
              "file-fault: failed seal keeps only written data without fwck");
        check(readU32LE(failedFile, 4) == 36 && readU32LE(failedFile, 40) == 0,
              "file-fault: failed seal leaves header unpatched");
        // Clearing the injection must not revive a closed/failed sink.
        if (mode == 0) sink.setFailFlush(false);
        if (mode == 1) sink.setFailClose(false);
        if (mode == 2) sink.setFailSeal(false);
        if (mode == 3) sink.setFailPatch(false);
        check(!sink.seal(2), "file-fault: repeated finalization after failure refused");
        check(readFile(sink.path()) == failedFile,
              "file-fault: refused repeat leaves partial artifact unchanged");
    }
    check(readFile(dir.path / "existing.wav") == oldArtifact,
          "file-fault: pre-existing artifact is never overwritten or removed");
}

void preparedTakeCaptureAbortPrefixAndReadFailureClassification() {
    using namespace assembler_test;
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    const std::array<auth::TrackKind, 2> kinds{auth::TrackKind::Programme,
                                               auth::TrackKind::Host};
    TempDir dir;
    PreparedWavTakeRequest request;
    request.directory = dir.path;
    request.destination = "prepared-capture-abort-prefix";
    request.roster = roster;
    request.channels = 1;
    request.sampleRate = 48000;
    request.bytesPerFrame = 4;
    request.framesPerBlock = 4;
    request.originFrame = 720;
    request.capacityBlocks = 4;
    request.generation = 1;
    request.domain = ma::ClockDomain{171, true};
    auto created = PreparedWavTake::create(request);
    check(created.ok && created.take && created.take->sink(auth::TrackKind::Programme)->ok() &&
              created.take->sink(auth::TrackKind::Host)->ok(),
          "capture-abort: prepared sinks are ready for the bounded synthetic take");
    std::array<std::uint8_t, 16> pBytes{}, hBytes{};
    for (std::size_t i = 0; i < pBytes.size(); ++i) {
        pBytes[i] = static_cast<std::uint8_t>(0x61u + i);
        hBytes[i] = static_cast<std::uint8_t>(0xB1u + i * 3u);
    }
    const std::array<fw::block_owner::OutputBlock, 2> outputs{{
        fw::block_owner::OutputBlock{auth::TrackKind::Programme,
                                     std::span<const std::uint8_t>(pBytes)},
        fw::block_owner::OutputBlock{auth::TrackKind::Host,
                                     std::span<const std::uint8_t>(hBytes)}}};
    check(created.take->owner().submit(created.take->ticket(), created.take->domain(),
                                       outputs, 0, 4).committed &&
              created.take->writer().pumpOnce().hadBlock &&
              created.take->sink(auth::TrackKind::Programme)->writtenFrames() == 4 &&
              created.take->sink(auth::TrackKind::Host)->writtenFrames() == 4,
          "capture-abort: one coherent block reaches both independent sinks");
    const ma::AssemblerResult pending =
        created.take->owner().abort();
    check(!pending.ok && pending.error == ma::AssemblerError::abort_pending &&
              created.take->owner().status().phase == fw::block_owner::OwnerPhase::aborted &&
              created.take->staging().status().producerQuiesced &&
              created.take->take().phase() == mt::CoordinatorPhase::running,
          "capture-abort: producer quiesce is pending until the writer completes abort");
    check(created.take->writer().requestAbort(st::StagingAbortReason::interrupted) &&
              created.take->writer().completeAbort().ok &&
              created.take->writer().phase() == mw::WriterPhase::aborted &&
              created.take->writer().error() == mw::WriterError::interrupted,
          "capture-abort: writer request/ack handshake completes the interrupted abort");
    const mt::CoordinatorStatus status = created.take->take().status();
    check(status.phase == mt::CoordinatorPhase::failed &&
              status.error == mt::CoordinatorError::interrupted &&
              status.committedFrames == 4 && status.acceptedFrames == 4 &&
              status.multi.has_value() && status.multi->recovered &&
              created.take->sink(auth::TrackKind::Programme)->ok() &&
              created.take->sink(auth::TrackKind::Host)->ok(),
          "capture-abort: coordinator seals only the delivered prefix and stays failed");
    const auto pFile = readFile(dir.path / "programme.wav");
    const auto hFile = readFile(dir.path / "host.wav");
    verifyWavHeaderWithOrigin(pFile, 1, 48000, 4, 720);
    verifyWavHeaderWithOrigin(hFile, 1, 48000, 4, 720);
    const auto spanOf = [](const std::vector<std::uint8_t>& bytes) {
        return std::span<const std::uint8_t>(bytes);
    };
    const std::array<WavDeliveryArtifact, 2> delivered{{
        WavDeliveryArtifact{auth::TrackKind::Programme, WavArtifactIdentity{1301}, spanOf(pFile),
                            created.owner},
        WavDeliveryArtifact{auth::TrackKind::Host, WavArtifactIdentity{1302}, spanOf(hFile),
                            created.owner}}};
    const TakeReadbackManifest abortedManifest =
        buildTakeReadbackManifest(status, created.owner, kinds, delivered);
    check(abortedManifest.valid && !abortedManifest.complete &&
              abortedManifest.outcome == TakeReadbackOutcome::recovered_common_prefix &&
              abortedManifest.reason == TakeManifestReason::recovered_common_prefix &&
              abortedManifest.issuer == created.owner.issuer &&
              abortedManifest.generation == created.owner.generation &&
              abortedManifest.committedFrames == 4 && abortedManifest.acceptedFrames == 4,
          "capture-abort: owner-bound manifest classifies real aborted files as recovered prefix");

    // A failed artifact read (truncated host readback) must be rejected,
    // never recovered, and must not change the current take state or files.
    const std::vector<std::uint8_t> truncatedHost(hFile.begin(), hFile.begin() + 43);
    std::array<WavDeliveryArtifact, 2> unreadable = delivered;
    unreadable[1].bytes = spanOf(truncatedHost);
    const TakeReadbackManifest readFailed =
        buildTakeReadbackManifest(status, created.owner, kinds, unreadable);
    check(!readFailed.valid && !readFailed.complete &&
              readFailed.outcome == TakeReadbackOutcome::rejected &&
              readFailed.error == TakeReadbackError::artifacts_invalid &&
              readFailed.reason == TakeManifestReason::artifacts_invalid,
          "capture-abort: failed artifact read is rejected as artifacts_invalid");
    const mt::CoordinatorStatus afterReadFailure = created.take->take().status();
    check(afterReadFailure.phase == status.phase &&
              afterReadFailure.error == status.error &&
              afterReadFailure.acceptedFrames == status.acceptedFrames &&
              afterReadFailure.committedFrames == status.committedFrames &&
              afterReadFailure.boundTrackCount == status.boundTrackCount &&
              afterReadFailure.boundDestination == status.boundDestination &&
              afterReadFailure.ticket == status.ticket &&
              readFile(dir.path / "programme.wav") == pFile &&
              readFile(dir.path / "host.wav") == hFile &&
              created.take->sink(auth::TrackKind::Programme)->ok() &&
              created.take->sink(auth::TrackKind::Host)->ok(),
          "capture-abort: rejected read failure leaves current state and files unchanged");
}

void preparedTakeActivationFailureRollsBackOwnedSinks() {
    using namespace assembler_test;
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    TempDir dir;
    PreparedWavTakeRequest request;
    request.directory = dir.path;
    request.destination = "prepared-activation-rollback";
    request.roster = roster;
    request.channels = 1;
    request.sampleRate = 48000;
    request.bytesPerFrame = 4;
    request.framesPerBlock = 4;
    request.capacityBlocks = 4;
    request.generation = 1;
    request.domain = ma::ClockDomain{181, false}; // Owner bind rejects untrusted domain.
    const auto failed = PreparedWavTake::create(request);
    bool directoryEmpty = true;
    for (const auto& entry : std::filesystem::directory_iterator(dir.path)) {
        (void)entry;
        directoryEmpty = false;
    }
    check(!failed.ok && !failed.take &&
              failed.error == PreparedTakeError::owner_bind_failed &&
              failed.trackIndex == 0 && failed.filesCleaned && directoryEmpty,
          "prepared-activation: failed owner bind rolls back both owned sinks and all files");
}

void disposableSinkAndPreparedCleanupRespectOwnedFilesAndPaths() {
    using namespace assembler_test;
    const std::vector<std::uint8_t> sentinel{'S', 'E', 'N', 'T', 'I', 'N', 'E', 'L'};
    const auto writeSentinel = [&](const std::filesystem::path& path) {
        std::ofstream out(path, std::ios::binary);
        check(out.good(), "sink-safety: create synthetic sentinel file");
        out.write(reinterpret_cast<const char*>(sentinel.data()),
                  static_cast<std::streamsize>(sentinel.size()));
    };
    TempDir outside;
    writeSentinel(outside.path / "sentinel.bin");
    const auto sentinelBytes = readFile(outside.path / "sentinel.bin");

    // Existing symlink target, dangling symlink and unrelated hardlink
    // in the restricted temp target must never be overwritten.
    {
        TempDir dir;
        std::error_code ec;
        std::filesystem::create_symlink(outside.path / "sentinel.bin", dir.path / "link.wav", ec);
        if (!ec) {
            DisposableWavSink sink(dir.path, "link.wav", 1, 48000);
            check(!sink.ok(), "sink-safety: existing symlink target is refused");
            check(std::filesystem::is_symlink(dir.path / "link.wav") &&
                      readFile(outside.path / "sentinel.bin") == sentinelBytes,
                  "sink-safety: refused symlink target and sentinel stay unchanged");
            std::error_code rm;
            std::filesystem::remove(dir.path / "link.wav", rm);
        }
        std::error_code danglingEc;
        std::filesystem::create_symlink(outside.path / "missing.bin", dir.path / "dangling.wav",
                                        danglingEc);
        if (!danglingEc) {
            DisposableWavSink sink(dir.path, "dangling.wav", 1, 48000);
            check(!sink.ok(), "sink-safety: dangling symlink is refused");
            check(std::filesystem::is_symlink(dir.path / "dangling.wav"),
                  "sink-safety: dangling symlink is preserved");
            std::error_code rm;
            std::filesystem::remove(dir.path / "dangling.wav", rm);
        }
        std::error_code hardEc;
        std::filesystem::create_hard_link(outside.path / "sentinel.bin", dir.path / "hard.wav",
                                          hardEc);
        if (!hardEc) {
            DisposableWavSink sink(dir.path, "hard.wav", 1, 48000);
            check(!sink.ok(), "sink-safety: pre-existing hardlink is refused");
            check(readFile(outside.path / "sentinel.bin") == sentinelBytes &&
                      std::filesystem::exists(dir.path / "hard.wav"),
                  "sink-safety: refused hardlink and sentinel stay unchanged");
            std::error_code rm;
            std::filesystem::remove(dir.path / "hard.wav", rm);
        }
        // A directory normalization failure (self-referential symlink
        // loop) and a non-directory target must fail before creating any
        // file in the caller's directory or elsewhere.
        std::error_code loopEc;
        std::filesystem::create_symlink("loop", dir.path / "loop", loopEc);
        if (!loopEc) {
            DisposableWavSink sink(dir.path / "loop", "bad.wav", 1, 48000);
            check(!sink.ok(), "sink-safety: path normalization loop fails closed");
        }
        writeSentinel(dir.path / "not-a-directory");
        DisposableWavSink notDir(dir.path / "not-a-directory", "bad.wav", 1, 48000);
        check(!notDir.ok() && readFile(dir.path / "not-a-directory") == sentinelBytes,
              "sink-safety: non-directory parent fails without touching its contents");
    }

    // Failure cleanup removes only a path that still names the exact
    // file created by that sink.
    {
        TempDir dir;
        DisposableWavSink owned(dir.path, "cleanup-owned.wav", 1, 48000);
        check(owned.ok() && owned.removeCreatedFile() &&
                  !std::filesystem::exists(dir.path / "cleanup-owned.wav"),
              "sink-safety: owned failed-creation cleanup removes the created file");
    }
#ifndef _WIN32
    {
        TempDir dir;
        const std::vector<std::uint8_t> payload(8, 0x5A); // 2 mono frames
        DisposableWavSink sink(dir.path, "handle-owned.wav", 1, 48000);
        check(sink.ok() && sink.append(payload, 0),
              "sink-safety: owned-handle sink accepts synthetic data");
        std::error_code ec;
        std::filesystem::rename(dir.path / "handle-owned.wav",
                                dir.path / "handle-original.wav", ec);
        check(!ec, "sink-safety: move created file aside inside temp dir");
        std::filesystem::create_symlink(outside.path / "sentinel.bin",
                                        dir.path / "handle-owned.wav", ec);
        check(!ec, "sink-safety: replace path with symlink to sentinel");
        check(sink.seal(2), "sink-safety: seal keeps using the owned handle");
        check(readFile(outside.path / "sentinel.bin") == sentinelBytes &&
                  std::filesystem::is_symlink(dir.path / "handle-owned.wav"),
              "sink-safety: seal never follows a replacement path symlink");
        const auto sealed = readFile(dir.path / "handle-original.wav");
        verifyWavHeader(sealed, 1, 48000, 2);
        check(sealed.size() == 44 + payload.size() &&
                  std::equal(payload.begin(), payload.end(), sealed.begin() + 44),
              "sink-safety: sealed original file carries the expected samples");

        DisposableWavSink replaced(dir.path, "cleanup-replaced.wav", 1, 48000);
        check(replaced.ok(), "sink-safety: second owned sink created");
        std::filesystem::rename(dir.path / "cleanup-replaced.wav",
                                dir.path / "cleanup-replaced-original.wav", ec);
        check(!ec, "sink-safety: move second created file aside");
        std::filesystem::create_symlink(outside.path / "sentinel.bin",
                                        dir.path / "cleanup-replaced.wav", ec);
        check(!ec, "sink-safety: replace cleanup path with symlink");
        check(!replaced.removeCreatedFile(), "sink-safety: cleanup refuses a replaced path");
        check(std::filesystem::is_symlink(dir.path / "cleanup-replaced.wav") &&
                  readFile(outside.path / "sentinel.bin") == sentinelBytes,
              "sink-safety: refused cleanup leaves replacement symlink and sentinel intact");
    }
#endif

    // Prepared creation rolls back only its own earlier sink when the
    // next target is an existing symlink or unrelated hardlink.
    {
        const std::array<auth::TakeTrack, 2> roster{
            auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
            auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
        TempDir prepDir;
        PreparedWavTakeRequest request;
        request.directory = prepDir.path;
        request.destination = "prepared-owned-cleanup";
        request.roster = roster;
        request.channels = 1;
        request.sampleRate = 48000;
        request.bytesPerFrame = 4;
        request.framesPerBlock = 4;
        request.capacityBlocks = 4;
        request.generation = 1;
        request.domain = ma::ClockDomain{161, true};
        std::error_code ec;
        std::filesystem::create_symlink(outside.path / "sentinel.bin",
                                        prepDir.path / "host.wav", ec);
        if (!ec) {
            const auto blocked = PreparedWavTake::create(request);
            check(!blocked.ok && !blocked.take &&
                      blocked.error == PreparedTakeError::sink_create_failed &&
                      blocked.trackIndex == 1 && blocked.filesCleaned &&
                      !std::filesystem::exists(prepDir.path / "programme.wav") &&
                      std::filesystem::is_symlink(prepDir.path / "host.wav") &&
                      readFile(outside.path / "sentinel.bin") == sentinelBytes,
                  "prepared-cleanup: existing symlink blocks second sink and only created file rolls back");
            std::error_code rm;
            std::filesystem::remove(prepDir.path / "host.wav", rm);
        }
        std::error_code hardEc;
        std::filesystem::create_hard_link(outside.path / "sentinel.bin",
                                          prepDir.path / "host.wav", hardEc);
        if (!hardEc) {
            const auto blocked = PreparedWavTake::create(request);
            check(!blocked.ok && !blocked.take &&
                      blocked.error == PreparedTakeError::sink_create_failed &&
                      blocked.trackIndex == 1 && blocked.filesCleaned &&
                      !std::filesystem::exists(prepDir.path / "programme.wav") &&
                      std::filesystem::exists(prepDir.path / "host.wav") &&
                      readFile(outside.path / "sentinel.bin") == sentinelBytes,
                  "prepared-cleanup: existing hardlink blocks second sink and sentinel is preserved");
        }
    }
}

void preparedTakeFailedCreatePreservesExistingCompletedArtifacts() {
    using namespace assembler_test;
    const std::array<auth::TakeTrack, 2> roster{
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Programme),
        auth::TakeTrack::reviewedTrack(auth::TrackKind::Host)};
    TempDir dir;
    PreparedWavTakeRequest request;
    request.directory = dir.path;
    request.destination = "prepared-existing-artifacts";
    request.roster = roster;
    request.channels = 1;
    request.sampleRate = 48000;
    request.bytesPerFrame = 4;
    request.framesPerBlock = 4;
    request.originFrame = 480;
    request.capacityBlocks = 4;
    request.generation = 1;
    request.domain = ma::ClockDomain{151, true};
    auto created = PreparedWavTake::create(request);
    check(created.ok && created.take, "prepared-fault: first take prepares");
    std::array<std::uint8_t, 16> pBytes{}, hBytes{};
    for (std::size_t i = 0; i < pBytes.size(); ++i) {
        pBytes[i] = static_cast<std::uint8_t>(0x51u + i);
        hBytes[i] = static_cast<std::uint8_t>(0x91u + i * 5u);
    }
    const std::array<fw::block_owner::OutputBlock, 2> outputs{{
        fw::block_owner::OutputBlock{auth::TrackKind::Programme,
                                     std::span<const std::uint8_t>(pBytes)},
        fw::block_owner::OutputBlock{auth::TrackKind::Host,
                                     std::span<const std::uint8_t>(hBytes)}}};
    check(created.take->owner().submit(created.take->ticket(), created.take->domain(),
                                       outputs, 0, 4).committed &&
              created.take->writer().pumpOnce().hadBlock &&
              created.take->owner().stop().ok &&
              created.take->writer().drainAndFinish().ok,
          "prepared-fault: first take seals complete artifacts");
    const auto oldProgramme = readFile(dir.path / "programme.wav");
    const auto oldHost = readFile(dir.path / "host.wav");

    PreparedWavTakeRequest second = request;
    second.destination = "prepared-existing-artifacts-2";
    const auto collision = PreparedWavTake::create(second);
    check(!collision.ok && !collision.take &&
              collision.error == PreparedTakeError::sink_create_failed &&
              collision.trackIndex == 0 && collision.filesCleaned &&
              readFile(dir.path / "programme.wav") == oldProgramme &&
              readFile(dir.path / "host.wav") == oldHost,
          "prepared-fault: failed create never overwrites or removes old artifacts");
    checkOnlyExpectedWavFiles(dir.path);
}

} // namespace

int main() {
    happyPathThreeTracks();
    shortWriteFallsBackToCommonPrefix();
    failedSealKeepsUnrecoveredFile();
    constructorGuards();
    firstFrameConsistency();
    flushFailureIsNotRecovered();
    clockOriginHappyPathThreeTracks();
    noOriginEndsAtData();
    originAfterFirstAppendIsIgnored();
    originSetButSealFailsLeavesNoFwck();
    exclusiveCreateSealRoundTrip();
    stereoSmoke();
    assemblerWriterDisposableWavEndToEnd();
    assemblerWriterShortWriteRejectsPartialAndKeepsCommonPrefix();
    assemblerWriterAbortAfterDeliveredPrefixRecoversCommonPrefix();
    assemblerWriterMockSinkFailureRecoversCommonPrefix();
    captureSeamDisposableWavCompleteAndMetadataClassification();
    captureSeamDisposableWavShortWriteRecoversPrefix();
    combinedNthTrackFlushAndSealFailuresKeepExplicitDisposition();
    preparedWavTakePreprovisionsAndRollsBackFailedCreation();
    preparedTakeSyntheticCallbackOrchestrationProbe();
    preparedTakeManifestRequiresSameOwnerGenerationAndLayout();
    preparedTakeCaptureAbortPrefixAndReadFailureClassification();
    preparedTakeActivationFailureRollsBackOwnedSinks();
    fileFinalizationFaultsAreTerminalAndPreserveExistingArtifacts();
    preparedTakeFailedCreatePreservesExistingCompletedArtifacts();
    disposableSinkAndPreparedCleanupRespectOwnedFilesAndPaths();
    captureRelativeOffsetMapsToNearMaxWavOriginReadback();
    variedBlockSizesNearMaxOriginSealAndRejectOldToken();
    std::cout << "Multitrack WAV passed (disposable synthetic sinks)\n";
    return 0;
}
