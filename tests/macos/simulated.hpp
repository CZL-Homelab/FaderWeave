// SPDX-License-Identifier: AGPL-3.0-only
// Simulated devices for the macOS tests.
#pragma once
#include "audio/coreaudio.hpp"
#include <cmath>
#include <iostream>
#include <map>
#include <numbers>
#include <optional>

#define check(condition) do { if (!(condition)) { \
    std::cerr << __FILE__ << ':' << __LINE__ << ": " #condition "\n"; std::_Exit(1); } } while (false)

namespace fw {
// A device with its own clock. Channels are interleaved or in separate buffers.
struct Simulated {
    Layout layout{48000, 512, 2, 0, 1};
    double drift = 1; // Actual rate over nominal rate.
    bool interleaved = true, missing = false;
    std::shared_ptr<Line> line; // Present while the device runs.
    unsigned opened = 0, open = 0;
    double next = 0, frequency = 440;
    std::uint64_t clock = 0;
    float level = .25f;
    std::vector<std::vector<float>> heard;
    std::mutex mutex;

    void tick(bool output) {
        const auto width = layout.channels, frames = layout.cycle;
        std::vector<float> samples(std::size_t{width} * frames, output ? 9.f : 0.f);
        const auto at = [&](unsigned channel, unsigned frame) -> float& {
            return samples[interleaved ? frame * width + channel : channel * frames + frame];
        };
        std::vector<std::byte> memory(offsetof(AudioBufferList, mBuffers) + width * sizeof(AudioBuffer));
        auto& list = *reinterpret_cast<AudioBufferList*>(memory.data());
        list.mNumberBuffers = interleaved ? 1 : width;
        for (unsigned i = 0; i < list.mNumberBuffers; ++i) {
            const auto count = interleaved ? width : 1;
            list.mBuffers[i] = {count, static_cast<UInt32>(count * frames * sizeof(float)), samples.data() + i * frames};
        }
        if (!output) {
            for (unsigned k = 0; k < frames; ++k) {
                const auto value = level * static_cast<float>(std::sin(2 * std::numbers::pi * frequency * static_cast<double>(clock + k) / layout.rate));
                at(layout.left, k) = at(layout.right, k) = value;
            }
            line->capture(list);
        } else {
            line->play(list);
            heard.resize(width);
            for (unsigned c = 0; c < width; ++c) {
                for (unsigned k = 0; k < frames; ++k) heard[c].push_back(at(c, k));
                const auto keep = static_cast<std::size_t>(layout.rate);
                if (heard[c].size() > keep) heard[c].erase(heard[c].begin(), heard[c].end() - static_cast<std::ptrdiff_t>(keep));
            }
        }
        clock += frames;
        next += frames / (layout.rate * drift);
    }
    // Amplitude of the tone over the last half second, and everything besides it.
    std::pair<double, double> measure(unsigned channel = 0) const {
        const auto& data = heard.at(channel);
        const auto window = static_cast<unsigned>(layout.rate / 2);
        check(data.size() >= window);
        const auto* first = data.data() + data.size() - window;
        const double step = 2 * std::numbers::pi * frequency / layout.rate;
        double re = 0, im = 0, rest = 0;
        for (unsigned i = 0; i < window; ++i) {
            re += first[i] * std::cos(step * i) * 2 / window;
            im += first[i] * std::sin(step * i) * 2 / window;
        }
        for (unsigned i = 0; i < window; ++i)
            rest = std::max(rest, std::abs(first[i] - re * std::cos(step * i) - im * std::sin(step * i)));
        return {std::hypot(re, im), rest};
    }
    // Sharpest bend relative to a clean tone, which gives 1. A skipped or repeated
    // sample stands out even while drift correction varies the pitch slightly.
    double bend() const {
        const auto& data = heard.at(0);
        double worst = 0;
        for (std::size_t i = data.size() / 2; i + 2 < data.size(); ++i)
            worst = std::max(worst, std::abs(double{data[i]} - 2.0 * data[i + 1] + data[i + 2]));
        const double step = 2 * std::numbers::pi * frequency / layout.rate;
        return worst / (.25 * step * step);
    }
};

struct SimulatedPort final : Port {
    Simulated& device;
    std::shared_ptr<Line> line;
    SimulatedPort(Simulated& d, std::shared_ptr<Line> l) : device(d), line(std::move(l)) { ++device.open; ++device.opened; }
    ~SimulatedPort() override {
        std::lock_guard lock(device.mutex);
        device.line.reset();
        --device.open;
    }
    Layout layout() const override { return device.layout; }
    void start() override {
        std::lock_guard lock(device.mutex);
        device.line = line;
    }
};

struct SimulatedHal final : Hal {
    std::map<std::wstring, Simulated> devices;
    std::vector<Endpoint> listed;
    std::vector<fw::Program> playing;
    std::chrono::milliseconds delay{0};
    std::optional<Moment> moment; // Simulated time, unless devices run on threads.
    Moment now() const noexcept override { return moment ? *moment : Hal::now(); }
    std::atomic<Access> access{Access::granted};
    std::atomic<unsigned> questions{0};
    Access microphone(const std::shared_ptr<Waker>&) override { ++questions; return access; }
    std::vector<Endpoint> endpoints() override { return listed; }
    std::vector<fw::Program> programs() override { return playing; }
    std::unique_ptr<Port> open(const Device& device, std::shared_ptr<Line> line) override {
        std::this_thread::sleep_for(delay);
        const auto found = devices.find(device.endpoint);
        if (found == devices.end() || found->second.missing) throw device.kind == Kind::app ? Fault::process : Fault::device;
        return std::make_unique<SimulatedPort>(found->second, std::move(line));
    }
    unsigned open() const {
        unsigned total = 0;
        for (const auto& [uid, device] : devices) total += device.open;
        return total;
    }
};
} // namespace fw
