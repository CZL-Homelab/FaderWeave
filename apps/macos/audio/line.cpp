// SPDX-License-Identifier: AGPL-3.0-only
#include "line.hpp"
#include <cstring>
#include <new>

namespace fw {
namespace {
struct Channel {
    float* samples = nullptr;
    unsigned stride = 0, frames = 0;
};
Channel locate(const AudioBufferList& list, unsigned index) noexcept {
    for (unsigned i = 0; i < list.mNumberBuffers; ++i) {
        const auto& buffer = list.mBuffers[i];
        const auto width = buffer.mNumberChannels;
        if (index >= width) { index -= width; continue; }
        if (!buffer.mData) break;
        return {static_cast<float*>(buffer.mData) + index, width,
                static_cast<unsigned>(buffer.mDataByteSize / (sizeof(float) * width))};
    }
    return {};
}
} // namespace

unsigned preferredCycle(double rate, unsigned current, unsigned least, unsigned most) noexcept {
    if (current <= rate / 80 || least > most) return current;
    return std::clamp(static_cast<unsigned>(rate / 100), least, most);
}

Waker::Waker() { if (!semaphore) throw std::bad_alloc(); }
Waker::~Waker() { dispatch_release(semaphore); }
void Waker::signal() noexcept {
    if (!pending.exchange(true)) dispatch_semaphore_signal(semaphore);
}
void Waker::wait(unsigned milliseconds) noexcept {
    dispatch_semaphore_wait(semaphore, dispatch_time(DISPATCH_TIME_NOW, std::int64_t{milliseconds} * NSEC_PER_MSEC));
    // Read the flag while clearing it, which makes the device's frames visible here.
    pending.exchange(false);
}

void Line::measure(unsigned frames) noexcept {
    if (frames > largest.load(std::memory_order_relaxed)) largest.store(frames, std::memory_order_relaxed);
}

void Line::capture(const AudioBufferList& list) noexcept {
    const auto l = locate(list, layout.left), r = locate(list, layout.right);
    const auto frames = std::min(l.frames, r.frames);
    if (!frames) return;
    measure(frames);
    const auto first = head.load(std::memory_order_relaxed);
    if (frames > capacity - (first - tail.load(std::memory_order_acquire))) {
        // The worker fell behind. It starts again from fresh sound.
        overrun = true;
    } else {
        for (unsigned i = 0; i < frames; ++i)
            data[(first + i) % capacity] = {l.samples[i * l.stride], r.samples[i * r.stride]};
        head.store(first + frames, std::memory_order_release);
    }
    waker->signal();
}

void Line::play(AudioBufferList& list) noexcept {
    for (unsigned i = 0; i < list.mNumberBuffers; ++i)
        if (list.mBuffers[i].mData) std::memset(list.mBuffers[i].mData, 0, list.mBuffers[i].mDataByteSize);
    const auto l = locate(list, layout.left), r = locate(list, layout.right);
    const auto frames = std::min(l.frames, r.frames);
    if (!frames) return;
    measure(frames);
    const auto first = tail.load(std::memory_order_relaxed);
    const auto ready = static_cast<unsigned>(std::min<std::uint64_t>(frames, head.load(std::memory_order_acquire) - first));
    for (unsigned i = 0; i < ready; ++i) {
        const auto frame = data[(first + i) % capacity];
        if (layout.left == layout.right) l.samples[i * l.stride] = (frame.l + frame.r) * .5f;
        else {
            l.samples[i * l.stride] = frame.l;
            r.samples[i * r.stride] = frame.r;
        }
    }
    tail.store(first + ready, std::memory_order_release);
    waker->signal();
}

unsigned Line::queued() const noexcept {
    // Either end calls this for its own side, so the other counter can only move closer.
    return static_cast<unsigned>(head.load(std::memory_order_acquire) - tail.load(std::memory_order_acquire));
}
unsigned Line::pop(std::span<Frame> frames) noexcept {
    const auto first = tail.load(std::memory_order_relaxed);
    const auto count = static_cast<unsigned>(std::min<std::uint64_t>(frames.size(), head.load(std::memory_order_acquire) - first));
    for (unsigned i = 0; i < count; ++i) frames[i] = data[(first + i) % capacity];
    tail.store(first + count, std::memory_order_release);
    return count;
}
void Line::push(std::span<const Frame> frames) noexcept {
    const auto first = head.load(std::memory_order_relaxed);
    const auto room = capacity - (first - tail.load(std::memory_order_acquire));
    const auto count = std::min<std::uint64_t>(frames.size(), room);
    for (unsigned i = 0; i < count; ++i) data[(first + i) % capacity] = frames[i];
    head.store(first + count, std::memory_order_release);
}
void Line::skip() noexcept { tail.store(head.load(std::memory_order_acquire), std::memory_order_release); }

void Line::notify(Notice notice) noexcept {
    notices[static_cast<unsigned>(notice)] = true;
    waker->signal();
}
bool Line::take(Notice notice) noexcept {
    auto& flag = notices[static_cast<unsigned>(notice)];
    return flag.load(std::memory_order_relaxed) && flag.exchange(false);
}
} // namespace fw
