// SPDX-License-Identifier: AGPL-3.0-only
// Device-free tests for the multitrack core writing real WAV files
// through DisposableWavSink into caller-created temporary directories.
// Synthetic PCM only: no devices, no user files, no production paths.
#include "audio/multitrack.hpp"
#include "disposable_wav_sink.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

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

void constructorGuards() {
    TempDir dir;
    DisposableWavSink missing(dir.path / "no-such-dir", "x.wav", 1, 48000);
    check(!missing.ok(), "guard: missing directory refused");
    DisposableWavSink badChannels(dir.path, "bad.wav", 3, 48000);
    check(!badChannels.ok(), "guard: 3 channels refused");
    check(!std::filesystem::exists(dir.path / "bad.wav"), "guard: no file for bad channels");
    DisposableWavSink escape(dir.path, "../escape.wav", 1, 48000);
    check(!escape.ok(), "guard: path-escaping basename refused");
    check(!std::filesystem::exists(dir.path.parent_path() / "escape.wav"), "guard: no escaped file");
    for (const char* bad : {"CON.wav", "com1.wav", "NUL", "lpt9.wav", "x:y.wav", ".hidden.wav",
                            "bad name.wav", "trailing.", "-lead.wav", ""}) {
        DisposableWavSink rejected(dir.path, bad, 1, 48000);
        check(!rejected.ok(), "guard: unsafe basename refused");
        if (!std::string_view(bad).empty())
            check(!std::filesystem::exists(dir.path / bad), "guard: no file for unsafe basename");
    }
    DisposableWavSink hugeRate(dir.path, "huge.wav", 1, 0xFFFFFFFFu);
    check(!hugeRate.ok(), "guard: byte-rate overflow sample rate refused");
    check(!std::filesystem::exists(dir.path / "huge.wav"), "guard: no file for overflow rate");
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

} // namespace

int main() {
    // DIAGNOSTIC ONLY: Windows crash localization, remove after fix.
    std::cerr << "[wav-trace] main: start" << std::endl;
    happyPathThreeTracks();
    std::cerr << "[wav-trace] main: happyPath done" << std::endl;
    shortWriteFallsBackToCommonPrefix();
    std::cerr << "[wav-trace] main: shortWrite done" << std::endl;
    failedSealKeepsUnrecoveredFile();
    std::cerr << "[wav-trace] main: failedSeal done" << std::endl;
    constructorGuards();
    std::cerr << "[wav-trace] main: constructorGuards done" << std::endl;
    firstFrameConsistency();
    std::cerr << "[wav-trace] main: firstFrame done" << std::endl;
    flushFailureIsNotRecovered();
    std::cerr << "[wav-trace] main: flushFailure done" << std::endl;
    clockOriginHappyPathThreeTracks();
    std::cerr << "[wav-trace] main: clockOrigin done" << std::endl;
    noOriginEndsAtData();
    std::cerr << "[wav-trace] main: noOrigin done" << std::endl;
    originAfterFirstAppendIsIgnored();
    std::cerr << "[wav-trace] main: lateOrigin done" << std::endl;
    originSetButSealFailsLeavesNoFwck();
    std::cerr << "[wav-trace] main: failedFwck done" << std::endl;
    exclusiveCreateSealRoundTrip();
    std::cerr << "[wav-trace] main: exclusive done" << std::endl;
    stereoSmoke();
    std::cerr << "[wav-trace] main: stereo done" << std::endl;
    std::cout << "Multitrack WAV passed (disposable synthetic sinks)\n";
    return 0;
}
