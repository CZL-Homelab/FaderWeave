// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "audio/multitrack.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace fw::test {

// Test-only disposable WAV sink for the multitrack R&D core. It writes
// float32 PCM WAV files into a caller-created temporary directory only:
// construction requires a simple, safe basename (alphanumeric first
// character, then letters/digits/dot/dash/underscore; no path
// separators, ADS colons, trailing dots, or Windows reserved device
// names), refuses missing directories and byte-rate overflow, and
// creates the file exclusively (O_CREAT|O_EXCL / CreateFileW CREATE_NEW) so it can never
// overwrite an existing file, symlink or dangling symlink. The path
// containment check through weakly_canonical is only a best-effort
// guard against accidental escapes and fails closed on normalization
// errors; it is not a TOCTOU security boundary. Exclusive creation and
// keeping all later truncate/header-patch/cleanup work on the same
// opened file handle are the actual no-overwrite/handle-ownership
// contract. This is a test-only disposable sink for caller-created
// temp directories and makes no general filesystem-security claim. It
// is linked only from test targets and is never part of fw_mix,
// Recorder or any host. append() rejects out-of-order or duplicate
// frame ranges and may be made to short-write via a byte budget;
// seal() returns false on any flush, close, truncate or header-patch
// failure and never claims success it did not achieve. When
// setOriginFrame() has been called before the first append, a
// successful seal() also appends an fwck clock-origin chunk after the
// data chunk; without an origin, seal() writes no extra chunk and the
// file ends at data.
class DisposableWavSink final : public MultiTrackSink {
public:
    // channels must be 1 or 2 (bytesPerFrame = channels * 4) and
    // sampleRate must be non-zero with sampleRate * bytesPerFrame
    // fitting in 32 bits. Construction leaves ok()==false and creates
    // no file when any guard fails.
    DisposableWavSink(std::filesystem::path directory, std::string_view basename,
                      std::uint32_t channels, std::uint32_t sampleRate);
    ~DisposableWavSink() override;
    DisposableWavSink(const DisposableWavSink&) = delete;
    DisposableWavSink& operator=(const DisposableWavSink&) = delete;

    bool ok() const { return ok_; }
    const std::filesystem::path& path() const { return path_; }
    std::uint32_t bytesPerFrame() const { return channels_ * 4; }
    std::uint64_t writtenBytes() const { return writtenBytes_; }
    std::uint64_t writtenFrames() const {
        return bytesPerFrame() == 0 ? 0 : writtenBytes_ / bytesPerFrame();
    }

    // Record the clock origin (first source frame) for the fwck chunk
    // written by a successful seal(). Only accepted before the first
    // append on an ok, unsealed sink; later calls are ignored. The
    // default (never called) writes no fwck chunk.
    void setOriginFrame(std::uint32_t firstFrame);

    // Fault injection for tests (disabled by default).
    // After `budget` data bytes have been written, append() writes only
    // what remains of the budget and returns false.
    void setAppendByteBudget(std::uint64_t budget) { appendBudget_ = budget; }
    // Make seal() fail at the flush stage (data stays on disk).
    void setFailFlush(bool fail) { failFlush_ = fail; }
    // Make seal() report a close failure after the handle is closed.
    void setFailClose(bool fail) { failClose_ = fail; }
    // Make seal() fail at the truncate/header-patch stage.
    void setFailSeal(bool fail) { failSeal_ = fail; }
    // Make patchHeader() fail after writing the optional fwck chunk,
    // exercising partial-seal cleanup/restoration.
    void setFailPatch(bool fail) { failPatch_ = fail; }

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override;
    // Truncate the file to `committed` frames and patch the WAV header.
    // Refuses (returns false) when sealing twice, when flush/close/
    // truncate/patch fails, or when committed exceeds what was written.
    bool seal(std::uint32_t committed) noexcept override;

    // Explicit failed-creation cleanup: close the owned handle and
    // remove only the path if it still names the exact file this sink
    // exclusively created (checked by the OS file identity). A replaced
    // path, symlink, dangling symlink or unrelated hardlink is left in
    // place and reported as not removed. Test-only and bounded; the
    // identity check is not a claim of general atomic security.
    bool removeCreatedFile() noexcept;

private:
    static constexpr std::size_t kHeaderBytes = 44;
    bool writeHeader();
    bool captureFileIdentity() noexcept;
    bool removeOwnedPath() noexcept;
    // Patch the RIFF/data sizes for `dataBytes` of data, and, when an
    // origin was set, append the fwck chunk (originFrame, sampleRate,
    // bytesPerFrame, committed frames) after the data. Uses the same
    // already-owned stream handle as append/seal, never reopens by path.
    // On any failure the file is left without the fwck chunk and
    // without a patched header.
    bool patchHeader(std::FILE* stream, std::uint64_t dataBytes, std::uint32_t committed);

    std::filesystem::path path_;
    std::uint32_t channels_ = 0;
    std::uint32_t sampleRate_ = 0;
    std::FILE* stream_ = nullptr;
    bool streamOpen_ = false;
    bool ok_ = false;
    bool sealed_ = false;
    bool sealFailed_ = false; // Terminal finalization failure on this sink.
    bool failFlush_ = false;
    bool failClose_ = false;
    bool failSeal_ = false;
    bool failPatch_ = false;
    std::uint64_t appendBudget_ = 0; // 0 means unlimited.
    std::uint64_t writtenBytes_ = 0;
    std::uint32_t nextFirstFrame_ = 0; // Appends must be contiguous and in order.
    bool hasOrigin_ = false;
    std::uint32_t originFrame_ = 0;
    bool hasFileIdentity_ = false;
#ifdef _WIN32
    std::uint32_t volumeSerial_ = 0;
    std::uint64_t fileIndex_ = 0;
#else
    std::uint64_t device_ = 0;
    std::uint64_t inode_ = 0;
#endif
};

} // namespace fw::test
