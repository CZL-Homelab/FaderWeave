// SPDX-License-Identifier: AGPL-3.0-only
#include "disposable_wav_sink.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h> // _O_BINARY for _open_osfhandle
#include <io.h>    // _open_osfhandle, _close
#include <windows.h> // CreateFileW, CloseHandle
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fw::test {
namespace {

bool isSafeChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_';
}

bool isReservedDeviceName(const std::string& stem) {
    static constexpr const char* kReserved[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2",
                                                "COM3", "COM4", "COM5", "COM6", "COM7", "COM8",
                                                "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5",
                                                "LPT6", "LPT7", "LPT8", "LPT9"};
    std::string upper;
    upper.reserve(stem.size());
    for (char c : stem) upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    for (const char* name : kReserved)
        if (upper == name) return true;
    return false;
}

// Simple, safe basename: alphanumeric first character, then only
// letters/digits/dot/dash/underscore, no trailing dot, and a stem that
// is not a Windows reserved device name. This rejects path separators,
// drive-relative and ADS forms (colon), and every other escape.
bool validBasename(std::string_view basename) {
    if (basename.empty() || basename.size() > 64) return false;
    if (!std::isalnum(static_cast<unsigned char>(basename.front()))) return false;
    if (basename.back() == '.') return false;
    for (char c : basename)
        if (!isSafeChar(c)) return false;
    const std::size_t dot = basename.find('.');
    return !isReservedDeviceName(std::string(basename.substr(0, dot)));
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

// Atomic exclusive create: fails if any file, symlink or dangling
// symlink already exists at `path`, so creation can never overwrite
// something the caller did not create.
std::FILE* openExclusive(const std::filesystem::path& path) {
#ifdef _WIN32
    // Win32 exclusive create: CREATE_NEW fails if any file, symlink
    // or dangling symlink already exists, so an existing file is
    // never overwritten -- the Windows analogue of O_CREAT|O_EXCL
    // below. The handle is converted with _O_BINARY so the CRT
    // stream never translates bytes. Avoid _wopen/_wfdopen here:
    // their variadic pmode handling made seal() fail on MSVC.
    const HANDLE handle = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return nullptr;
    const int fd = ::_open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY);
    if (fd < 0) {
        ::CloseHandle(handle);
        return nullptr;
    }
    std::FILE* stream = ::fdopen(fd, "wb");
    if (!stream) ::_close(fd);
    return stream;
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return nullptr;
    std::FILE* stream = ::fdopen(fd, "wb");
    if (!stream) ::close(fd);
    return stream;
#endif
}

std::FILE* openReadWrite(const std::filesystem::path& path) {
#ifdef _WIN32
    return ::_wfopen(path.c_str(), L"r+b");
#else
    return std::fopen(path.c_str(), "r+b");
#endif
}

} // namespace

DisposableWavSink::DisposableWavSink(std::filesystem::path directory, std::string_view basename,
                                     std::uint32_t channels, std::uint32_t sampleRate)
    : channels_(channels), sampleRate_(sampleRate) {
    if (channels != 1 && channels != 2) return;
    if (sampleRate == 0 || sampleRate > std::numeric_limits<std::uint32_t>::max() / bytesPerFrame()) return;
    if (!validBasename(basename)) return;
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec) || ec) return;
    path_ = directory / std::filesystem::path(std::string(basename));
    // The file must stay inside the caller's directory. Check both
    // canonicalization errors and empty results explicitly; comparing
    // two failed empty paths must never be treated as containment.
    std::error_code dirError;
    std::error_code fileError;
    const std::filesystem::path canonicalDir =
        std::filesystem::weakly_canonical(directory, dirError);
    const std::filesystem::path canonicalFile =
        std::filesystem::weakly_canonical(path_, fileError);
    if (dirError || fileError || canonicalDir.empty() ||
        canonicalFile.parent_path() != canonicalDir)
        return;
    stream_ = openExclusive(path_);
    if (!stream_) return; // Already exists (or cannot create): never overwrite.
    streamOpen_ = true;
    if (!writeHeader()) {
        // Only a file we just exclusively created exists here.
        std::fclose(stream_);
        stream_ = nullptr;
        streamOpen_ = false;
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

void DisposableWavSink::setOriginFrame(std::uint32_t firstFrame) {
    // Only before the first append: once bytes are on disk the origin
    // is no longer a pre-run declaration, and a sealed sink is done.
    if (!ok_ || sealed_ || writtenBytes_ != 0) return;
    hasOrigin_ = true;
    originFrame_ = firstFrame;
}

bool DisposableWavSink::patchHeader(std::uint64_t dataBytes, std::uint32_t committed) {
    // fwck chunk: 8-byte chunk header + 16-byte payload.
    static constexpr std::uint64_t kFwckChunkBytes = 24;
    const std::uint64_t extraBytes = hasOrigin_ ? kFwckChunkBytes : 0;
    if (dataBytes > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) - 36 - extraBytes)
        return false;
    std::FILE* stream = openReadWrite(path_);
    if (!stream) return false;
    bool ok = true;
    if (hasOrigin_) {
        std::uint8_t chunk[kFwckChunkBytes] = {};
        putTag(chunk + 0, "fwck");
        putU32LE(chunk + 4, 16); // Payload size.
        putU32LE(chunk + 8, originFrame_);
        putU32LE(chunk + 12, sampleRate_);
        putU32LE(chunk + 16, bytesPerFrame());
        putU32LE(chunk + 20, committed);
        ok = std::fseek(stream, static_cast<long>(kHeaderBytes + dataBytes), SEEK_SET) == 0 &&
             std::fwrite(chunk, 1, kFwckChunkBytes, stream) == kFwckChunkBytes;
    }
    // Simulated partial patch: the optional fwck bytes were written but
    // the header fields were not; the failure path below must restore
    // both sides before closing the stream.
    ok = ok && !failPatch_;
    const std::uint32_t riffSize =
        36U + static_cast<std::uint32_t>(dataBytes) + static_cast<std::uint32_t>(extraBytes);
    std::uint8_t field[4];
    putU32LE(field, riffSize);
    ok = ok && std::fseek(stream, 4, SEEK_SET) == 0 && std::fwrite(field, 1, 4, stream) == 4;
    putU32LE(field, static_cast<std::uint32_t>(dataBytes));
    ok = ok && std::fseek(stream, 40, SEEK_SET) == 0 && std::fwrite(field, 1, 4, stream) == 4;
    ok = ok && std::fflush(stream) == 0;
    ok = ok && std::fclose(stream) == 0;
    if (ok) return true;
    // Patch failure must leave no fwck chunk and no patched header,
    // exactly as if seal had never reached the patch: truncate any
    // fwck bytes back off and restore the placeholder header sizes.
    std::error_code ec;
    std::filesystem::resize_file(path_, kHeaderBytes + dataBytes, ec);
    if (std::FILE* fix = openReadWrite(path_)) {
        putU32LE(field, 36);
        const bool riff = std::fseek(fix, 4, SEEK_SET) == 0 && std::fwrite(field, 1, 4, fix) == 4;
        putU32LE(field, 0);
        const bool data = std::fseek(fix, 40, SEEK_SET) == 0 && std::fwrite(field, 1, 4, fix) == 4;
        std::fclose(fix);
        (void)(riff && data);
    }
    return false;
}

bool DisposableWavSink::append(std::span<const std::uint8_t> bytes, std::uint32_t firstFrame) noexcept {
    if (!ok_ || sealed_ || !streamOpen_) return false;
    if (bytes.size() % bytesPerFrame() != 0) return false;
    if (firstFrame != nextFirstFrame_) return false; // Out of order or duplicate.
    std::size_t writable = bytes.size();
    if (appendBudget_ != 0 && writtenBytes_ + writable > appendBudget_) {
        writable = static_cast<std::size_t>(appendBudget_ > writtenBytes_ ? appendBudget_ - writtenBytes_ : 0);
        if (std::fwrite(bytes.data(), 1, writable, stream_) != writable) return false;
        writtenBytes_ += writable;
        return false; // Short write: the batch was not fully accepted.
    }
    if (std::fwrite(bytes.data(), 1, writable, stream_) != writable) return false;
    writtenBytes_ += writable;
    nextFirstFrame_ += static_cast<std::uint32_t>(writable / bytesPerFrame());
    return true;
}

bool DisposableWavSink::seal(std::uint32_t committed) noexcept {
    if (!ok_ || sealed_ || sealFailed_) return false;
    // Flush and close, checking both: a failed finalization means the
    // sink could not truncate or patch, not that written bytes are
    // lost, and never counts as recovered.
    if (streamOpen_) {
        const bool flushed = std::fflush(stream_) == 0;
        const bool closed = std::fclose(stream_) == 0 && !failClose_;
        stream_ = nullptr;
        streamOpen_ = false;
        if (!flushed || !closed || failFlush_) {
            sealFailed_ = true;
            return false;
        }
    }
    // A rejected prefix/range is a validation refusal, not a failed
    // finalization: no frame is fabricated and a corrected seal() may
    // still patch the already written bytes. It leaves the header
    // unpatched exactly as a failed seal does.
    const std::uint64_t dataBytes =
        static_cast<std::uint64_t>(committed) * bytesPerFrame();
    if (dataBytes > writtenBytes_) return false; // Never fabricate frames.
    if (dataBytes > std::numeric_limits<std::uint32_t>::max() - 36 - (hasOrigin_ ? 24 : 0))
        return false; // RIFF range, including any fwck chunk.
    // From here the sink is terminal on failure: a repeated seal can
    // neither claim completion nor patch the file a second time.
    if (failSeal_) {
        sealFailed_ = true;
        return false;
    }
    std::error_code ec;
    std::filesystem::resize_file(path_, kHeaderBytes + dataBytes, ec);
    if (ec) {
        sealFailed_ = true;
        return false;
    }
    if (!patchHeader(dataBytes, committed)) {
        sealFailed_ = true;
        return false;
    }
    sealed_ = true;
    return true;
}

} // namespace fw::test
