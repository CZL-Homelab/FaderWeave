// SPDX-License-Identifier: AGPL-3.0-only
#include "disposable_wav_sink.hpp"

#include <cstdio>
#include <cstring>
#include <system_error>

namespace fw::test {
namespace {

bool validBasename(std::string_view basename) {
    if (basename.empty() || basename == "." || basename == "..") return false;
    return basename.find('/') == std::string_view::npos &&
           basename.find('\\') == std::string_view::npos;
}

void putTag(std::uint8_t* at, const char* tag) {
    std::memcpy(at, tag, 4);
}

void putU16LE(std::uint8_t* at, std::uint16_t value) {
    at[0] = static_cast<std::uint8_t>(value & 0xff);
    at[1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
}

void putU32LE(std::uint8_t* at, std::uint32_t value) {
    at[0] = static_cast<std::uint8_t>(value & 0xff);
    at[1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    at[2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
    at[3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
}

} // namespace

DisposableWavSink::DisposableWavSink(std::filesystem::path directory, std::string_view basename,
                                     std::uint32_t channels, std::uint32_t sampleRate)
    : channels_(channels), sampleRate_(sampleRate) {
    if (channels != 1 && channels != 2) return;
    if (sampleRate == 0 || !validBasename(basename)) return;
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec)) return;
    path_ = directory / std::filesystem::path(std::string(basename));
    if (std::filesystem::exists(path_, ec)) return;
    stream_ = std::fopen(path_.c_str(), "wb");
    if (!stream_) return;
    if (!writeHeader()) {
        std::fclose(stream_);
        stream_ = nullptr;
        std::error_code rm;
        std::filesystem::remove(path_, rm);
        return;
    }
    ok_ = true;
}

DisposableWavSink::~DisposableWavSink() {
    if (stream_) std::fclose(stream_);
}

bool DisposableWavSink::writeHeader() {
    std::uint8_t header[kHeaderBytes] = {};
    putTag(header + 0, "RIFF");
    putU32LE(header + 4, 36); // Placeholder; patched by seal().
    putTag(header + 8, "WAVE");
    putTag(header + 12, "fmt ");
    putU32LE(header + 16, 16);
    putU16LE(header + 20, 3); // IEEE float.
    putU16LE(header + 22, static_cast<std::uint16_t>(channels_));
    putU32LE(header + 24, sampleRate_);
    putU32LE(header + 28, sampleRate_ * bytesPerFrame());
    putU16LE(header + 32, static_cast<std::uint16_t>(bytesPerFrame()));
    putU16LE(header + 34, 32);
    putTag(header + 36, "data");
    putU32LE(header + 40, 0); // Placeholder; patched by seal().
    return std::fwrite(header, 1, kHeaderBytes, stream_) == kHeaderBytes;
}

bool DisposableWavSink::patchHeader(std::uint64_t dataBytes) {
    std::FILE* stream = std::fopen(path_.c_str(), "r+b");
    if (!stream) return false;
    const std::uint32_t riffSize = 36U + static_cast<std::uint32_t>(dataBytes);
    std::uint8_t field[4];
    putU32LE(field, riffSize);
    const bool riff = std::fseek(stream, 4, SEEK_SET) == 0 &&
                      std::fwrite(field, 1, 4, stream) == 4;
    putU32LE(field, static_cast<std::uint32_t>(dataBytes));
    const bool data = std::fseek(stream, 40, SEEK_SET) == 0 &&
                      std::fwrite(field, 1, 4, stream) == 4;
    std::fclose(stream);
    return riff && data;
}

bool DisposableWavSink::append(std::span<const std::uint8_t> bytes, std::uint32_t /*firstFrame*/) noexcept {
    if (!ok_ || sealed_ || !stream_) return false;
    if (bytes.size() % bytesPerFrame() != 0) return false;
    std::size_t writable = bytes.size();
    if (appendBudget_ != 0 && writtenBytes_ + writable > appendBudget_) {
        writable = static_cast<std::size_t>(appendBudget_ > writtenBytes_ ? appendBudget_ - writtenBytes_ : 0);
        if (std::fwrite(bytes.data(), 1, writable, stream_) != writable) return false;
        writtenBytes_ += writable;
        return false; // Short write: the batch was not fully accepted.
    }
    if (std::fwrite(bytes.data(), 1, writable, stream_) != writable) return false;
    writtenBytes_ += writable;
    return true;
}

bool DisposableWavSink::seal(std::uint32_t committed) noexcept {
    if (!ok_ || sealed_) return false;
    // Flush and close first: a failed seal means the sink could not
    // truncate or patch, not that already-written bytes are lost.
    if (stream_) {
        std::fflush(stream_);
        std::fclose(stream_);
        stream_ = nullptr;
    }
    if (failSeal_) return false;
    const std::uint64_t dataBytes =
        static_cast<std::uint64_t>(committed) * bytesPerFrame();
    if (dataBytes > writtenBytes_) return false; // Never fabricate frames.
    std::error_code ec;
    std::filesystem::resize_file(path_, kHeaderBytes + dataBytes, ec);
    if (ec) return false;
    if (!patchHeader(dataBytes)) return false;
    sealed_ = true;
    return true;
}

} // namespace fw::test
