// SPDX-License-Identifier: AGPL-3.0-only
#include "record_file.hpp"
#include <fcntl.h>
#include <linux/magic.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <utility>

namespace fw {
namespace {
class File {
    int handle;
public:
    explicit File(int fd = -1) noexcept : handle(fd) {}
    ~File() { if (handle >= 0) ::close(handle); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    int get() const noexcept { return handle; }
    int release() noexcept { return std::exchange(handle, -1); }
};

// A dropped connection could block the writer for minutes.
bool local(int fd) noexcept {
    struct statfs info{};
    if (fstatfs(fd, &info)) return false;
    constexpr std::array<std::uint32_t, 7> network{NFS_SUPER_MAGIC, SMB_SUPER_MAGIC, CIFS_SUPER_MAGIC,
        SMB2_SUPER_MAGIC, V9FS_MAGIC, AFS_SUPER_MAGIC, CEPH_SUPER_MAGIC};
    return std::find(network.begin(), network.end(), static_cast<std::uint32_t>(info.f_type)) == network.end();
}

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
            // Hold the folder open so that it cannot change between the checks
            // and the creation. System links such as /home are normal here.
            const File folder(::open(path.substr(0, slash + 1).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
            if (folder.get() < 0 || !local(folder.get())) return RecordError::destination;
            File target(::openat(folder.get(), path.c_str() + slash + 1,
                O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
            if (target.get() < 0) return errno == EEXIST ? RecordError::exists : RecordError::destination;
            struct stat info{};
            if (fstat(target.get(), &info) || !S_ISREG(info.st_mode)) return RecordError::destination;
            file = target.release();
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
