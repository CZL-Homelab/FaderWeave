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
// construction refuses missing directories, existing files, basenames
// that escape the directory, and unsupported channel counts, and it
// never creates directories. It is linked only from test targets and is
// never part of fw_mix, Recorder or any host. append() may be made to
// short-write via a byte budget and seal() may be made to fail, so
// tests can verify real truncation to the common prefix.
class DisposableWavSink final : public MultiTrackSink {
public:
    // channels must be 1 or 2 (bytesPerFrame = channels * 4).
    // Construction leaves ok()==false and creates no file when the
    // directory is missing or not a directory, the basename is empty or
    // escapes the directory, or a file with that name already exists.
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

    // Fault injection for tests (disabled by default).
    // After `budget` data bytes have been written, append() writes only
    // what remains of the budget and returns false.
    void setAppendByteBudget(std::uint64_t budget) { appendBudget_ = budget; }
    void setFailSeal(bool fail) { failSeal_ = fail; }

    bool append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept override;
    // Truncate the file to `committed` frames and patch the WAV header.
    // Refuses (returns false) when the sink cannot be truncated, when
    // sealing twice, or when committed exceeds what was actually written.
    bool seal(std::uint32_t committed) noexcept override;

private:
    static constexpr std::size_t kHeaderBytes = 44;
    bool writeHeader();
    bool patchHeader(std::uint64_t dataBytes);

    std::filesystem::path path_;
    std::uint32_t channels_ = 0;
    std::uint32_t sampleRate_ = 0;
    std::FILE* stream_ = nullptr;
    bool ok_ = false;
    bool sealed_ = false;
    bool failSeal_ = false;
    std::uint64_t appendBudget_ = 0; // 0 means unlimited.
    std::uint64_t writtenBytes_ = 0;
};

} // namespace fw::test
