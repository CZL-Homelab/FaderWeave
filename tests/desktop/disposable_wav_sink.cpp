// SPDX-License-Identifier: AGPL-3.0-only
#include "disposable_wav_sink.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h> // _O_* flags for _wopen
#include <io.h>    // _wfdopen, _close
#include <sys/stat.h> // _S_IREAD, _S_IWRITE (pmode for _wopen with _O_CREAT)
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
    // _wopen is variadic: when _O_CREAT (or _O_TEMPFILE) is set, the
    // third argument is the creation pmode. Omitting it reads an
    // unset register, so the file could be created with unusable
    // permissions and seal()'s flush/close then fails even though
    // append() had only buffered the data. Pass the real CRT flags
    // from <fcntl.h> and _S_IREAD|_S_IWRITE from <sys/stat.h> -- the
    // Windows analogue of the POSIX 0600 below -- and keep _O_EXCL
    // so an existing file is never overwritten.
    const int fd = ::_wopen(path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                            _S_IREAD | _S_IWRITE);
    if (fd < 0) return nullptr;
    std::FILE* stream = ::_wfdopen(fd, L"wb");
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
    if (!std::filesystem::is_directory(directory, ec)) return;
    path_ = directory / std::filesystem::path(std::string(basename));
    // The file must stay inside the caller's directory.
    if (std::filesystem::weakly_canonical(path_, ec).parent_path() !=
        std::filesystem::weakly_canonical(directory, ec))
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

bool DisposableWavSink::patchHeader(std::uint64_t dataBytes) {
    std::fstream stream(path_, std::ios::binary | std::ios::in | std::ios::out);
    if (!stream) return false;
    const std::uint32_t riffSize = 36U + static_cast<std::uint32_t>(dataBytes);
    std::uint8_t field[4];
    putU32LE(field, riffSize);
    stream.seekp(4, std::ios::beg);
    stream.write(reinterpret_cast<const char*>(field), 4);
    const bool riff = stream.good();
    putU32LE(field, static_cast<std::uint32_t>(dataBytes));
    stream.seekp(40, std::ios::beg);
    stream.write(reinterpret_cast<const char*>(field), 4);
    const bool data = stream.good();
    stream.flush();
    const bool flushed = stream.good();
    stream.close();
    return riff && data && flushed && !stream.fail();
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
    if (!ok_ || sealed_) return false;
    // Flush and close first, checking both: a failed seal means the
    // sink could not truncate or patch, not that written bytes are
    // lost, and never counts as recovered.
    if (streamOpen_) {
        const bool flushed = std::fflush(stream_) == 0;
        const bool closed = std::fclose(stream_) == 0;
        stream_ = nullptr;
        streamOpen_ = false;
        if (!flushed || !closed || failFlush_) return false;
    }
    if (failSeal_) return false;
    const std::uint64_t dataBytes =
        static_cast<std::uint64_t>(committed) * bytesPerFrame();
    if (dataBytes > writtenBytes_) return false; // Never fabricate frames.
    if (dataBytes > std::numeric_limits<std::uint32_t>::max() - 36) return false; // RIFF range.
    std::error_code ec;
    std::filesystem::resize_file(path_, kHeaderBytes + dataBytes, ec);
    if (ec) return false;
    if (!patchHeader(dataBytes)) return false;
    sealed_ = true;
    return true;
}

} // namespace fw::test
