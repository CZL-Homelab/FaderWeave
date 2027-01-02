// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/backend.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <span>

namespace fw {

// The replacement process loopback stays on its own COM thread. One producer
// writes frames, one mixer drains them. Overflow discards the discontinuous
// tail. The audio thread never waits for discovery, activation or teardown.
class ReturnAudio {
    static constexpr unsigned capacity = Timeline::capacity;
    std::array<Frame,capacity> frames{};
    std::atomic<unsigned> head{}, tail{}, reset{};
    unsigned seen = 0;
    bool playing = false;
public:
    std::atomic<bool> cancel{false}, live{false};
    void discontinuity(unsigned) noexcept { ++reset; }
    void capture(unsigned, std::span<const Frame> data) noexcept {
        const auto write = head.load();
        if (data.size() > capacity - (write-tail.load())) { ++reset; return; }
        unsigned n = write;
        for (const auto frame : data) frames[n++ % capacity] = frame;
        head = n;
    }
    template<class Sink>
    void drain(unsigned i, Sink& feed) noexcept {
        const auto generation = reset.load();
        const bool active = live && !cancel;
        const auto end = head.load();
        if (!active || generation != seen) {
            if (playing) feed.discontinuity(i);
            playing = false;
            seen = generation;
            tail = end;
            return;
        }
        unsigned start = tail.load();
        while (start != end) {
            const auto count = std::min(end-start, capacity-start%capacity);
            feed.capture(i,std::span(frames).subspan(start%capacity,count));
            start += count;
        }
        playing = true;
        tail = end;
    }
};

} // namespace fw
