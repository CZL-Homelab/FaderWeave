// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "mixer.hpp"
#include "recorder.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fw {

enum class Kind { empty, input, output, loopback, app, media };
struct Device {
    Kind kind = Kind::empty;
    // The endpoint is private to the platform. Expose only the key, title and optional display metadata.
    std::wstring key, title, endpoint;
    std::uint32_t pid = 0;
    std::uint64_t birth = 0;
    unsigned hz = 0, channels = 0;
    bool preferred = false;
};
using Catalog = std::vector<Device>;

struct Patch {
    std::array<Device, maxInputs> inputs{};
    std::array<Device, maxOutputs> outputs{};
};

enum class Fault { none, init, capture, render, busy, permission, device, process, format, stream, stalled };

// Thrown by a backend with its native error code. Leave the fault at none when
// the code has no specific meaning. The session then reports the current stage.
struct Failure {
    Fault fault = Fault::none;
    std::uint32_t detail = 0;
};

// The only way for a backend to exchange samples with the mix.
class Feed {
    Mixer& mixer;
    Recorder& recorder;
public:
    std::uint64_t captured = 0, rendered = 0;
    Feed(Mixer& mix, Recorder& take) : mixer(mix), recorder(take) {}

    void discontinuity(unsigned slot) noexcept { mixer.discontinuity(slot); }
    unsigned tailFrames(unsigned slot) const noexcept { return mixer.tailFrames(slot); }
    void finish(unsigned slot) noexcept { mixer.finishInput(slot); }
    void capture(unsigned slot, std::span<const Frame> block) noexcept {
        mixer.capture(slot, block);
        captured += block.size();
    }
    void render(unsigned slot, std::span<Frame> block) noexcept {
        // A stop or a new take during rendering must invalidate this block.
        const auto take = recorder.ticket();
        mixer.render(slot, block);
        recorder.push(take, slot, block);
        rendered += block.size();
    }
};

// Optional owner-thread controls. A choice is an index into a particular
// native review, never a process ID or a command to open an arbitrary target.
struct AppNotice {
    std::wstring state;
    bool enabled = false, waiting = false;
    unsigned review = 0;
    std::vector<std::wstring> choices;
};
struct AppControl {
    virtual ~AppControl() = default;
    virtual bool poll(AppNotice&) = 0;
    virtual void request(std::wstring_view op, unsigned review, unsigned choice) = 0;
};

// Optional local player. Locations come from native foreground approval only.
// The renderer receives transport state, never a local path or URL.
enum class MediaState { idle, loading, playing, paused, stopping, ended, failed };
struct MediaStatus {
    MediaState state = MediaState::idle;
    unsigned seconds = 0;
    bool operator==(const MediaStatus&) const = default;
};
struct MediaControl {
    virtual ~MediaControl() = default;
    virtual void play(std::wstring location, bool remote) noexcept = 0;
    virtual void command(std::wstring_view op) noexcept = 0;
    virtual MediaStatus status() noexcept = 0;
};

// One run on one platform audio API, in stereo float at fw::rate. The session
// owns state, ordering and error reporting. A backend only opens the reviewed
// devices it is given, without falling back to a default endpoint.
//
// The default worker owns setup, IO and cleanup. Opt-in backends keep setup
// and cleanup on the stream owner and run ready/wait/read/write on a pump.
// Report errors by throwing Failure or Fault.
class Backend {
public:
    enum class Side { input, output };
    struct Port {
        unsigned capacity = 0;
        virtual ~Port() = default;
    };
    using PortPtr = std::unique_ptr<Port>;
    struct Exchange {
        // The owner opens, starts, validates and destroys ports. The pump
        // exchanges pointers only. A null replacement detaches a failed port.
        virtual PortPtr prepare(const Device&) = 0;
        virtual PortPtr exchange(Side, unsigned, PortPtr) noexcept = 0;
        virtual void leavePump() noexcept = 0;
        virtual ~Exchange() = default;
    };
    virtual Exchange* exchangeService() noexcept { return nullptr; }
    virtual ~Backend() = default;

    virtual AppControl* application(unsigned) noexcept { return nullptr; }
    virtual MediaControl* player() noexcept { return nullptr; }
    virtual void enter() = 0;
    // Return the buffer size in frames for an output, or zero for an input.
    virtual unsigned open(Side side, unsigned slot, const Device& device) = 0;
    virtual void start(Side side, unsigned slot) = 0;
    // All streams have started. Raise the worker's priority here.
    virtual void ready() = 0;
    // Return on stream activity, cancellation or after the timeout.
    virtual void wait(unsigned milliseconds) = 0;
    // On exchange backends, after an app raises Fault::process and detaches,
    // read only drains its bounded return queue. The pump may do this before
    // applying a control change, still at most once per iteration.
    virtual void read(unsigned slot, Feed& feed) = 0;
    virtual void write(unsigned slot, Feed& feed) = 0;
    // Always called once, including after a failed or partial enter().
    virtual void close() noexcept = 0;

    // Any thread, at any time before destruction. Wake wait() and a blocking open().
    virtual void cancel() noexcept = 0;
};
using BackendFactory = std::unique_ptr<Backend> (*)();
} // namespace fw
