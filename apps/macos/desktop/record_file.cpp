// SPDX-License-Identifier: AGPL-3.0-only
#include "record_file.hpp"
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <utility>

namespace fw {
namespace {
class WaveFile final : public RecordSink {
    const std::string path;
    int file = -1;

    bool put(std::span<const std::uint8_t> bytes, off_t at) noexcept {
        while (!bytes.empty()) {
            if (interrupted()) return false;
            const auto sent = at < 0 ? ::write(file, bytes.data(), bytes.size()) :
                ::pwrite(file, bytes.data(), bytes.size(), at);
            if (sent < 0 && errno == EINTR) continue;
            if (sent <= 0) return false;
            bytes = bytes.subspan(static_cast<std::size_t>(sent));
            if (at >= 0) at += sent;
        }
        return true;
    }
public:
    explicit WaveFile(std::string name) : path(std::move(name)) {}
    ~WaveFile() override { if (file >= 0) ::close(file); }

    RecordError open() noexcept override {
        const auto slash = path.rfind('/');
        if (path.empty() || path[0] != '/' || path.find('\0') != std::string::npos || path.size() - slash < 6 ||
            !path.ends_with(".wav") || interrupted()) return RecordError::destination;
        try {
            // A dropped connection could block the writer for minutes. The save
            // dialog grants this file only, so do not open its folder.
            struct statfs volume{};
            if (statfs(path.substr(0, slash + 1).c_str(), &volume) || !(volume.f_flags & MNT_LOCAL)) return RecordError::destination;
            file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (file < 0) return errno == EEXIST ? RecordError::exists : RecordError::destination;
            return RecordError::none;
        } catch (...) { return RecordError::destination; }
    }
    bool append(std::span<const std::uint8_t> bytes) noexcept override { return put(bytes, -1); }
    bool seal(std::span<const std::uint8_t> header, unsigned fileBytes) noexcept override {
        // Recover as much as possible after a short write.
        const bool trimmed = !interrupted() && !ftruncate(file, fileBytes);
        const bool patched = put(header, 0);
        const bool flushed = !interrupted() && !fsync(file);
        const bool closed = !::close(std::exchange(file, -1));
        return trimmed && patched && flushed && closed;
    }
};
} // namespace

std::unique_ptr<RecordSink> waveFile(std::string path) { return std::make_unique<WaveFile>(std::move(path)); }
} // namespace fw
