// SPDX-License-Identifier: AGPL-3.0-only
#include "coreaudio.hpp"
#include "audio/fingerprint.hpp"
#include <AudioToolbox/AudioConverter.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <time.h>
#include <unistd.h>
#include <chrono>
#include <map>

namespace fw {
namespace {
using namespace std::chrono_literals;
constexpr unsigned maxBlock = 2048;

// Converts between a device rate and fw::rate. The supplier returns how many
// frames it wrote. Zero means that nothing more is available for now.
class Converter {
    static constexpr OSStatus dry = 'dry ';
    AudioConverterRef handle = nullptr;
    std::array<Frame, maxBlock> staging{};

    static AudioStreamBasicDescription format(double hertz) noexcept {
        AudioStreamBasicDescription f{};
        f.mSampleRate = hertz;
        f.mFormatID = kAudioFormatLinearPCM;
        f.mFormatFlags = kAudioFormatFlagsNativeFloatPacked;
        f.mBytesPerPacket = f.mBytesPerFrame = sizeof(Frame);
        f.mFramesPerPacket = 1;
        f.mChannelsPerFrame = 2;
        f.mBitsPerChannel = 32;
        return f;
    }
    template<class Supply> struct Call { Converter& self; Supply& supply; };
public:
    ~Converter() { close(); }
    void close() noexcept {
        if (handle) AudioConverterDispose(std::exchange(handle, nullptr));
    }
    void open(double from, double to) {
        close();
        if (from == to) return;
        const auto in = format(from), out = format(to);
        if (const auto error = AudioConverterNew(&in, &out, &handle)) throw Failure{Fault::format, static_cast<std::uint32_t>(error)};
        // Live sound has no future samples to read ahead.
        UInt32 prime = kConverterPrimeMethod_None, quality = kAudioConverterQuality_High;
        AudioConverterSetProperty(handle, kAudioConverterPrimeMethod, sizeof(prime), &prime);
        AudioConverterSetProperty(handle, kAudioConverterSampleRateConverterQuality, sizeof(quality), &quality);
    }
    void reset() noexcept { if (handle) AudioConverterReset(handle); }
    explicit operator bool() const noexcept { return handle; }

    template<class Supply> unsigned fill(std::span<Frame> out, Supply supply) {
        Call<Supply> call{*this, supply};
        AudioBufferList list{1, {{2, static_cast<UInt32>(out.size_bytes()), out.data()}}};
        UInt32 count = static_cast<UInt32>(out.size());
        const auto error = AudioConverterFillComplexBuffer(handle,
            [](AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* context) -> OSStatus {
                auto& [self, supply] = *static_cast<Call<Supply>*>(context);
                const auto size = supply(std::span(self.staging).first(std::min<UInt32>(*packets, maxBlock)));
                *packets = size;
                data->mBuffers[0] = {2, static_cast<UInt32>(size * sizeof(Frame)), self.staging.data()};
                return size ? noErr : dry;
            }, &call, &count, &list, nullptr);
        if (error && error != dry) throw Failure{Fault::stream, static_cast<std::uint32_t>(error)};
        return count;
    }
};

class Stream {
    Device device;
    std::shared_ptr<Line> line;
    std::unique_ptr<Port> port;
    Layout layout;
    Converter converter;
    std::chrono::milliseconds lastRead{0}, lastWrite{0}, firstRepair{0};
    unsigned repairs = 0;
    bool received = false;

    bool output() const noexcept { return device.kind == Kind::output; }
    unsigned target() const noexcept { return 2 * std::max(layout.cycle, line->longest()); }
    void inspect(unsigned cycle) const {
        // The mixer holds 20 ms of each input. Longer gaps between packets would
        // break up the sound, so refuse the device instead.
        const auto length = cycle * rate / layout.rate;
        if (length > (output() ? maxBlock : Timeline::target) || 2 * cycle > Line::capacity) throw Fault::format;
    }
    // True after the device was opened again.
    bool check(Hal& hal, const std::shared_ptr<Waker>& waker) {
        if (line->take(Line::Notice::lost)) throw device.kind == Kind::app ? Fault::process : Fault::device;
        const bool stopped = line->take(Line::Notice::stopped);
        const bool changed = line->take(Line::Notice::changed) && port->layout() != layout;
        if (!stopped && !changed) return false;
        // A Bluetooth headset lowers its rate when its microphone opens. Follow
        // that on the same device, but do not chase one that keeps changing.
        const auto now = hal.now().elapsed;
        if (now - firstRepair > 10s) { firstRepair = now; repairs = 0; }
        if (++repairs > 5) throw Fault::format;
        connect(hal, waker);
        start(hal);
        return true;
    }
    void connect(Hal& hal, const std::shared_ptr<Waker>& waker) {
        port.reset();
        line = std::make_shared<Line>(waker);
        port = hal.open(device, line);
        layout = port->layout();
        if (!(layout.rate >= 8000) || !layout.cycle || !layout.channels ||
            std::max(layout.left, layout.right) >= layout.channels) throw Fault::format;
        inspect(layout.cycle);
        if (output()) converter.open(rate, layout.rate);
        else converter.open(layout.rate, rate);
        line->prepare(layout);
        received = false;
    }
public:
    unsigned open(Hal& hal, const std::shared_ptr<Waker>& waker, const Device& reviewed) {
        device = reviewed;
        connect(hal, waker);
        return output() ? static_cast<unsigned>(std::lround(target() * rate / layout.rate)) : 0;
    }
    void start(Hal& hal) {
        port->start();
        lastWrite = hal.now().awake;
    }
    // Drop what arrived while other devices were still starting.
    void settle(Hal& hal) noexcept {
        if (!port) return;
        if (!output()) line->skip();
        line->overran();
        lastWrite = hal.now().awake;
    }
    void read(Hal& hal, const std::shared_ptr<Waker>& waker, unsigned slot, Feed& feed, std::span<Frame> scratch) {
        if (check(hal, waker)) feed.discontinuity(slot);
        if (line->overran()) {
            line->skip();
            converter.reset();
            feed.discontinuity(slot);
        }
        auto left = line->queued(); // Later packets wait for the next visit.
        if (!left) return;
        inspect(line->longest());
        const auto now = hal.now().elapsed;
        if (received && now - lastRead > 120ms) {
            converter.reset();
            feed.discontinuity(slot);
        }
        lastRead = now;
        received = true;
        const auto pull = [&](std::span<Frame> frames) {
            const auto count = line->pop(frames.first(std::min<std::size_t>(frames.size(), left)));
            left -= count;
            return count;
        };
        for (;;) {
            const auto count = converter ? converter.fill(scratch, pull) : pull(scratch);
            if (count) feed.capture(slot, scratch.first(count));
            if (count < scratch.size()) break;
        }
    }
    void write(Hal& hal, const std::shared_ptr<Waker>& waker, unsigned slot, Feed& feed, std::span<Frame> scratch) {
        check(hal, waker);
        inspect(std::max(layout.cycle, line->longest()));
        const auto now = hal.now().awake;
        const auto queued = line->queued();
        if (queued >= target()) {
            if (now - lastWrite > 2s) throw Fault::stalled;
            return;
        }
        for (auto left = target() - queued; left;) {
            const auto block = scratch.first(std::min<std::size_t>(left, scratch.size()));
            if (converter) converter.fill(block, [&](std::span<Frame> frames) {
                feed.render(slot, frames);
                return static_cast<unsigned>(frames.size());
            });
            else feed.render(slot, block);
            line->push(block);
            left -= static_cast<unsigned>(block.size());
        }
        lastWrite = now;
    }
    void close() noexcept {
        port.reset();
        converter.close();
        line.reset();
    }
};

class CoreAudio final : public Backend {
    Hal& hal;
    const std::shared_ptr<Waker> waker = std::make_shared<Waker>();
    std::atomic<bool> cancelled{false};
    std::array<Stream, maxInputs> ins;
    std::array<Stream, maxOutputs> outs;
    std::array<Frame, maxBlock> scratch{};
    Stream& stream(Side side, unsigned slot) { return side == Side::output ? outs[slot] : ins[slot]; }
public:
    explicit CoreAudio(Hal& system) : hal(system) {}
    void enter() override {}
    // Core Audio cannot interrupt a call in progress. Check between calls.
    unsigned open(Side side, unsigned slot, const Device& device) override {
        // A stop also ends the wait for the user's answer.
        if (device.kind == Kind::input) for (Access access; (access = hal.microphone(waker)) != Access::granted; waker->wait(250))
            if (cancelled || access == Access::denied) throw cancelled ? Fault::none : Fault::permission;
        if (cancelled) throw Fault::none;
        return stream(side, slot).open(hal, waker, device);
    }
    void start(Side side, unsigned slot) override {
        if (cancelled) throw Fault::none;
        stream(side, slot).start(hal);
    }
    void ready() override {
        for (auto& input : ins) input.settle(hal);
        for (auto& output : outs) output.settle(hal);
        // Best effort. The thread ends with the run.
        mach_timebase_info_data_t base{};
        mach_timebase_info(&base);
        const auto ticks = [&](std::uint64_t microseconds) {
            return static_cast<std::uint32_t>(microseconds * 1000 * base.denom / base.numer);
        };
        thread_time_constraint_policy_data_t policy{ticks(10000), ticks(5000), ticks(10000), TRUE};
        thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
            reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    }
    void wait(unsigned milliseconds) override { waker->wait(milliseconds); }
    void read(unsigned slot, Feed& feed) override { ins[slot].read(hal, waker, slot, feed, scratch); }
    void write(unsigned slot, Feed& feed) override { outs[slot].write(hal, waker, slot, feed, scratch); }
    void close() noexcept override {
        for (auto& output : outs) output.close();
        for (auto& input : ins) input.close();
    }
    void cancel() noexcept override {
        cancelled = true;
        waker->signal();
    }
};
} // namespace

Moment Hal::now() const noexcept {
    using std::chrono::duration_cast, std::chrono::milliseconds, std::chrono::nanoseconds;
    return {duration_cast<milliseconds>(nanoseconds(clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW))),
            duration_cast<milliseconds>(nanoseconds(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)))};
}

Catalog scanCoreAudio(Hal& hal) {
    Catalog list;
    const auto devices = hal.endpoints();
    const auto add = [&](Kind kind, const wchar_t* prefix, const Endpoint& item) {
        const std::string_view bytes(reinterpret_cast<const char*>(item.uid.data()), item.uid.size() * sizeof(wchar_t));
        list.push_back({kind, prefix + fingerprint(bytes), item.name, item.uid});
    };
    for (const auto& item : devices) if (item.input) add(Kind::input, L"i:", item);
    for (const auto& item : devices) if (item.output) {
        add(Kind::output, L"o:", item);
        add(Kind::loopback, L"l:", item);
    }
    std::map<std::pair<Kind, std::wstring>, unsigned> duplicates;
    for (const auto& item : list) ++duplicates[{item.kind, item.title}];
    for (auto& item : list)
        if (duplicates[{item.kind, item.title}] > 1) item.title += L"  ·  " + item.key.substr(2, 6);
    for (const auto& item : hal.programs()) {
        if (item.pid == static_cast<std::uint32_t>(getpid()) || !item.birth) continue;
        const auto pid = std::to_wstring(item.pid);
        list.push_back({Kind::app, L"a:" + pid + L":" + std::to_wstring(item.birth),
            item.name + L"  ·  PID " + pid, {}, item.pid, item.birth});
    }
    return list;
}
std::unique_ptr<Backend> createCoreAudio(Hal& hal) { return std::make_unique<CoreAudio>(hal); }
} // namespace fw
