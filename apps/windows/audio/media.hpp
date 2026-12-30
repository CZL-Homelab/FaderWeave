// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "devices.hpp"
#include <atomic>
#include <mutex>
#include <thread>

namespace fw::media {

bool directUrl(std::wstring_view url) noexcept;
std::wstring approve(HWND owner, unsigned slot, bool zh, std::wstring_view url) noexcept;

// One optional player per session. The worker owns the reader, downloaded
// bytes and Media Foundation. Only the pump consumes the stereo FIFO.
class Player final : public MediaControl {
public:
    ~Player() override { close(); }
    void play(std::wstring location, bool remote) noexcept override;
    void command(std::wstring_view op) noexcept override;
    MediaStatus status() noexcept override;
    void close() noexcept;
    void read(unsigned slot, Feed& feed, std::span<Frame> scratch, std::uint64_t now) noexcept;

private:
    void produce(std::wstring location, bool remote) noexcept;
    bool enqueue(std::span<const Frame> block) noexcept;
    void begin() noexcept;
    std::mutex control; // Owner / UI only. Neither worker nor pump locks it.
    std::thread worker;
    bool closed = false;
    std::atomic<MediaState> state{MediaState::idle}, terminal{MediaState::idle};
    std::atomic<unsigned> generation{0};
    std::atomic_uint64_t first{0}, last{0}, played{0};
    static constexpr unsigned capacity = 16384;
    std::array<Frame,capacity> queue{};
    // Pump only. The frame clock is independent of the number of outputs.
    unsigned seen = 0, tail = 0, release = 0;
    bool active = false;
    std::uint64_t previous = 0;
};

} // namespace fw::media
