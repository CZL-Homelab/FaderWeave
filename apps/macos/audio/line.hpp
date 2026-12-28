// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/backend.hpp"
#include <CoreAudioTypes/CoreAudioTypes.h>
#include <dispatch/dispatch.h>
#include <atomic>
#include <memory>

namespace fw {

// How a device exchanges samples. Channels count from zero across all of its
// streams. A mono device uses the same channel twice.
struct Layout {
    double rate = 0;
    unsigned cycle = 0; // Frames per callback at the device rate.
    unsigned channels = 0, left = 0, right = 0;
    bool operator==(const Layout&) const = default;
};

// Bluetooth headsets keep the usual 512 frames at a low rate, which arrive too
// far apart for the mixer's reserve. Ask for 10 ms there and leave others alone.
unsigned preferredCycle(double rate, unsigned current, unsigned least, unsigned most) noexcept;

// Wakes the audio worker from any device thread. Repeated signals collapse into one.
class Waker {
    dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
    std::atomic<bool> pending{false};
public:
    Waker();
    ~Waker();
    Waker(const Waker&) = delete;
    Waker& operator=(const Waker&) = delete;
    void signal() noexcept;
    void wait(unsigned milliseconds) noexcept;
};

// Carries stereo frames between one device callback and the audio worker. The
// callback only copies, so it never waits for the mixer. Each side owns one end.
class Line {
public:
    static constexpr unsigned capacity = 16384;

    explicit Line(std::shared_ptr<Waker> worker) : waker(std::move(worker)) {}
    void prepare(const Layout& next) noexcept { layout = next; } // Before the device starts.

    // Device callback.
    void capture(const AudioBufferList& data) noexcept;
    void play(AudioBufferList& data) noexcept;

    // Audio worker.
    unsigned queued() const noexcept;
    unsigned pop(std::span<Frame> frames) noexcept;
    void push(std::span<const Frame> frames) noexcept;
    void skip() noexcept;
    bool overran() noexcept { return overrun.exchange(false); }
    unsigned longest() const noexcept { return largest.load(std::memory_order_relaxed); }

    // Any thread. The worker decides what to do about each one.
    enum class Notice { lost, changed, stopped };
    void notify(Notice notice) noexcept;
    bool take(Notice notice) noexcept;
private:
    const std::shared_ptr<Waker> waker;
    Layout layout{};
    std::array<Frame, capacity> data{};
    std::atomic<std::uint64_t> head{0}, tail{0};
    std::atomic<unsigned> largest{0};
    std::atomic<bool> overrun{false};
    std::array<std::atomic<bool>, 3> notices{};

    void measure(unsigned frames) noexcept;
};
} // namespace fw
