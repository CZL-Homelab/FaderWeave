// SPDX-License-Identifier: AGPL-3.0-only
#include "disposable_wav_sink.hpp"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h> // _O_BINARY for _open_osfhandle
#include <io.h>    // _open_osfhandle, _close, _get_osfhandle, _fileno, _chsize_s
#include <windows.h> // CreateFileW, CloseHandle
#else
#include <fcntl.h>
#include <sys/stat.h>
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

bool seekStream(std::FILE* stream, std::uint64_t offset) {
#ifdef _WIN32
    return ::_fseeki64(stream, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return ::fseeko(stream, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool truncateStream(std::FILE* stream, std::uint64_t bytes) {
#ifdef _WIN32
    return ::_chsize_s(::_fileno(stream), static_cast<__int64>(bytes)) == 0;
#else
    return ::ftruncate(::fileno(stream), static_cast<off_t>(bytes)) == 0;
#endif
}

// Atomic exclusive create: fails if any file, symlink or dangling
// symlink already exists at `path`, so creation can never overwrite
// something the caller did not create. The returned stream stays the
// sole handle used for append/seal/patch/cleanup; paths are never
// reopened for mutation.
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
    // Best-effort pre-open containment guard for accidental escapes:
    // reject normalization errors and any path whose normalized parent
    // differs from the normalized caller directory. Any path can be
    // swapped after this check, so the actual non-overwrite guarantee
    // is exclusive creation below plus keeping mutation/cleanup on the
    // owned handle, not this canonical comparison.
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
    if (!captureFileIdentity()) {
        std::fclose(stream_);
        stream_ = nullptr;
        streamOpen_ = false;
        // No identity means cleanup cannot verify; avoid deleting a
        // path that may have been swapped, accepting a possible leak.
        return;
    }
    if (!writeHeader()) {
        // Only a file we just exclusively created and still own is
        // removed, after closing the handle, and only if the path still
        // names that exact file.
        std::fclose(stream_);
        stream_ = nullptr;
        streamOpen_ = false;
        (void)removeOwnedPath();
        hasFileIdentity_ = false;
        return;
    }
    ok_ = true;
}

DisposableWavSink::~DisposableWavSink() {
    if (stream_) std::fclose(stream_);
}

bool DisposableWavSink::captureFileIdentity() noexcept {
    if (!stream_ || !streamOpen_) return false;
#ifdef _WIN32
    const int fd = ::_fileno(stream_);
    if (fd < 0) return false;
    const intptr_t raw = ::_get_osfhandle(fd);
    if (raw == -1) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!::GetFileInformationByHandle(reinterpret_cast<HANDLE>(raw), &info)) return false;
    volumeSerial_ = info.dwVolumeSerialNumber;
    fileIndex_ = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) |
                 static_cast<std::uint64_t>(info.nFileIndexLow);
#else
    struct stat info {};
    if (::fstat(::fileno(stream_), &info) != 0) return false;
    device_ = static_cast<std::uint64_t>(info.st_dev);
    inode_ = static_cast<std::uint64_t>(info.st_ino);
#endif
    hasFileIdentity_ = true;
    return true;
}

bool DisposableWavSink::removeOwnedPath() noexcept {
    if (!hasFileIdentity_) return false;
#ifdef _WIN32
    const DWORD attributes = ::GetFileAttributesW(path_.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = ::GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return false;
    const HANDLE handle = ::CreateFileW(
        path_.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool got = ::GetFileInformationByHandle(handle, &info) != 0;
    ::CloseHandle(handle);
    if (!got || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        info.dwVolumeSerialNumber != volumeSerial_ ||
        ((static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) |
         static_cast<std::uint64_t>(info.nFileIndexLow)) != fileIndex_)
        return false;
    return ::DeleteFileW(path_.c_str()) != 0;
#else
    struct stat info {};
    if (::lstat(path_.c_str(), &info) != 0)
        return errno == ENOENT || errno == ENOTDIR;
    if (!S_ISREG(info.st_mode)) return false;
    if (static_cast<std::uint64_t>(info.st_dev) != device_ ||
        static_cast<std::uint64_t>(info.st_ino) != inode_)
        return false;
    return ::unlink(path_.c_str()) == 0;
#endif
}

bool DisposableWavSink::removeCreatedFile() noexcept {
    if (stream_) {
        std::fclose(stream_);
        stream_ = nullptr;
        streamOpen_ = false;
    }
    if (!hasFileIdentity_) return false;
    const bool removed = removeOwnedPath();
    if (removed) hasFileIdentity_ = false;
    return removed;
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

bool DisposableWavSink::patchHeader(std::FILE* stream, std::uint64_t dataBytes,
                                    std::uint32_t committed) {
    // fwck chunk: 8-byte chunk header + 16-byte payload.
    static constexpr std::uint64_t kFwckChunkBytes = 24;
    const std::uint64_t extraBytes = hasOrigin_ ? kFwckChunkBytes : 0;
    if (dataBytes > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) - 36 - extraBytes)
        return false;
    bool ok = true;
    if (hasOrigin_) {
        std::uint8_t chunk[kFwckChunkBytes] = {};
        putTag(chunk + 0, "fwck");
        putU32LE(chunk + 4, 16); // Payload size.
        putU32LE(chunk + 8, originFrame_);
        putU32LE(chunk + 12, sampleRate_);
        putU32LE(chunk + 16, bytesPerFrame());
        putU32LE(chunk + 20, committed);
        ok = seekStream(stream, kHeaderBytes + dataBytes) &&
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
    ok = ok && seekStream(stream, 4) && std::fwrite(field, 1, 4, stream) == 4;
    putU32LE(field, static_cast<std::uint32_t>(dataBytes));
    ok = ok && seekStream(stream, 40) && std::fwrite(field, 1, 4, stream) == 4;
    ok = ok && std::fflush(stream) == 0;
    if (ok) return true;
    // Patch failure must leave no fwck chunk and no patched header,
    // exactly as if seal had never reached the patch: flush any buffered
    // fwck bytes, truncate them back off and restore the placeholder
    // header sizes on the same already-owned handle.
    (void)std::fflush(stream);
    (void)truncateStream(stream, kHeaderBytes + dataBytes);
    putU32LE(field, 36);
    const bool riff = seekStream(stream, 4) && std::fwrite(field, 1, 4, stream) == 4;
    putU32LE(field, 0);
    const bool data = seekStream(stream, 40) && std::fwrite(field, 1, 4, stream) == 4;
    (void)std::fflush(stream);
    (void)(riff && data);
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
    // A rejected prefix/range is a validation refusal, not a failed
    // finalization: no frame is fabricated and a corrected seal() may
    // still patch the already written bytes. It leaves the stream open
    // and the header unpatched exactly as a failed seal does.
    const std::uint64_t dataBytes =
        static_cast<std::uint64_t>(committed) * bytesPerFrame();
    if (dataBytes > writtenBytes_) {
        if (stream_) (void)std::fflush(stream_); // Keep written bytes visible; stream stays open.
        return false; // Never fabricate frames.
    }
    if (dataBytes > std::numeric_limits<std::uint32_t>::max() - 36 - (hasOrigin_ ? 24 : 0)) {
        if (stream_) (void)std::fflush(stream_);
        return false; // RIFF range, including any fwck chunk.
    }
    // Flush and close checks: a failed finalization means the sink
    // could not truncate or patch, not that written bytes are lost,
    // and never counts as recovered. All later mutation stays on the
    // same exclusive-creation handle; the path is never reopened.
    if (std::fflush(stream_) != 0 || failFlush_) {
        std::fclose(stream_);
        stream_ = nullptr;
        streamOpen_ = false;
        sealFailed_ = true;
        return false;
    }
    if (failClose_ || failSeal_) {
        std::fclose(stream_);
        stream_ = nullptr;
        streamOpen_ = false;
        sealFailed_ = true;
        return false;
    }
    if (!truncateStream(stream_, kHeaderBytes + dataBytes)) {
        std::fclose(stream_);
        stream_ = nullptr;
        streamOpen_ = false;
        sealFailed_ = true;
        return false;
    }
    const bool patched = patchHeader(stream_, dataBytes, committed);
    const bool closed = std::fclose(stream_) == 0;
    stream_ = nullptr;
    streamOpen_ = false;
    if (!patched || !closed) {
        sealFailed_ = true;
        return false;
    }
    sealed_ = true;
    return true;
}

} // namespace fw::test
