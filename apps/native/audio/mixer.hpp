// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "effects.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>

namespace fw {

inline constexpr unsigned period = 480; // 10 ms at the internal sample rate.

// Convert imported dB and millisecond values once on the control thread.
// The original Studio gate uses a smoothed detector and full attenuation.
struct Gate {
    float threshold = 0.00562f, damping = 0;
    double attack = 0.01036, release = 0.00069;
    unsigned hold = rate / 10;
    bool usePeak = false;
    static Gate fromSettings(double thresholdDb, double attackMs, double holdMs,
                             double releaseMs, double dampingDb) noexcept;
    bool operator==(const Gate&) const = default;
};

struct Processing {
    bool highPass = false;
    bool gate = false;
    bool compressor = false;
    bool mono = false;
    bool invert = false;
    Gate shape{};
};

enum class BusMode { stereo, mono, swap };

// One output setting, isolated histories per contributing input. The
// session owns storage on the control thread only while delay is enabled.
inline constexpr unsigned maxSyncMs = 250, maxSyncFrames = maxSyncMs * (rate/1000);
using SyncBank = std::array<std::array<Frame,maxSyncFrames>,maxInputs>;
struct Alignment {
    unsigned frames = 0;
    SyncBank* storage = nullptr;
    bool reset = false;
    bool valid() const noexcept { return frames <= maxSyncFrames && (!frames || storage); }
};

// One route's coalesced state transitions since the last audio-thread apply.
// Local wet/bypass boundaries are tracked separately from route restarts so
// a closed/reopened path still flushes while a neighboring processor survives.
struct RestartCell {
    std::uint16_t local = 0; // rack node bits whose dry/bypass boundary changed
    bool hard = false;       // close/reopen, structural or explicit restart
    constexpr operator bool() const noexcept { return hard || local != 0; }
    RestartCell& operator=(bool value) noexcept { hard = value; local = 0; return *this; }
    bool operator==(const RestartCell&) const = default;
};

struct RestartFlags {
    std::array<std::array<RestartCell, maxOutputs>, maxInputs> routes{};
    std::array<std::uint16_t, maxOutputs> localBus{};
    auto& operator[](unsigned input) noexcept { return routes[input]; }
    const auto& operator[](unsigned input) const noexcept { return routes[input]; }
    bool operator==(const RestartFlags&) const = default;
};

struct Matrix {
    // Input-major coefficients. Zero on both sides closes a path immediately.
    std::array<std::array<Frame, maxOutputs>, maxInputs> sends{};
    std::array<Processing, maxInputs> processing{};
    std::array<BusMode, maxOutputs> modes{};
    fx::Plan effects{};
    std::array<Alignment,maxOutputs> alignment{};
    // Preserve a closed gate even when a later update reopens it before the
    // audio thread has consumed the first one.
    RestartFlags restart{};
    void replace(const Matrix& next) noexcept;
    unsigned inputs = 0, outputs = 0;
};

// A single local diagnostic subscription. Low four bits select a one-based
// input. The generation distinguishes two visits to the same input.
struct CapturePeaks {
    unsigned selection = 0;
    bool packet = false;
    Frame raw{}, preGate{}, processed{};
};

struct Meters {
    CapturePeaks capture{};
    std::array<Frame, maxInputs> inputs{};
    std::array<Frame, maxOutputs> outputs{};
    std::array<bool, maxOutputs> limited{};
    // Read-only compressor gain reduction per input, recorded by the audio
    // thread from the last processed block. `live` marks an enabled
    // compressor that has processed audio since the previous read; `gain`
    // is the linear factor actually applied to that block (1 = none). The
    // reading is never derived from input or output peaks: an off, reset
    // or not-yet-rendered input stays unavailable instead.
    std::array<float, maxInputs> compressorGain{};
    std::array<bool, maxInputs> compressorLive{};
    // Read-only FX compressor gain reduction by stable DSP slot (see
    // fx::Engine::compressorReading). Recorded by the audio thread from the
    // last block each rack processed; unavailable until then, and after a
    // plan change, reset or clear of the owning rack.
    std::array<fx::CompressorReading, fx::maxNodes> fxCompressor{};
    unsigned resyncs = 0;
};

inline void accumulate(Frame& peak, Frame value) noexcept {
    peak.l = std::max(peak.l, std::abs(value.l));
    peak.r = std::max(peak.r, std::abs(value.r));
}

class Channel {
    Processing switches{};
    Frame previous{}, high{};
    float detector = 0, gateDetector = 0, gain = 1;
    double envelope = 0;
    unsigned hold = 0;
public:
    void configure(Processing next) noexcept;
    void clearAudio() noexcept { previous = high = {}; }
    bool hasAudio() const noexcept { return previous.l!=0 || previous.r!=0 || high.l!=0 || high.r!=0; }
    bool sameState(const Channel& other) const noexcept;
    bool passthrough() const noexcept {
        // Let process() clear any old detector on the first block after bypass.
        return detector == 0 && !switches.highPass && !switches.gate &&
            !switches.compressor && !switches.mono && !switches.invert;
    }
    // Read-only compressor metering state. The gain is the linear factor
    // actually applied to the last processed block; it is meaningful only
    // while the compressor switch is on, and 1 means no reduction.
    bool compressorEnabled() const noexcept { return switches.compressor; }
    float compressorGain() const noexcept { return gain; }
    Frame process(Frame sample, CapturePeaks* peaks = nullptr) noexcept;
};

// One writer and one independent read position per output clock. The entire
// signal path is owned by a single audio thread, including both sides of a FIFO.
class Timeline {
    friend class Mixer;
public:
    static constexpr unsigned capacity = 8192;
    static constexpr unsigned target = period * 2;
    struct Cursor {
        double at = 0;
        bool primed = false;
        void skip(std::uint64_t end) noexcept { at = static_cast<double>(end); primed = false; }
    };
    void put(Frame value) noexcept { data[head++ % capacity] = value; }
    std::uint64_t end() const noexcept { return head; }
    void read(Cursor& cursor, std::span<Frame> destination, Frame& current, Frame targetGain,
              unsigned& resyncs) const noexcept;
private:
    std::array<Frame, capacity> data{};
    std::uint64_t head = 0;
};

struct InputBranch {
    Timeline queue;
    Channel filter;
    unsigned destinations = 0;
    std::uint64_t sharedAt = 0;
};

// Control-side ownership only. Slots grow with the number of simultaneous
// high-passed sends. Published slots do not move during a session.
class InputBranches {
    std::array<std::array<std::unique_ptr<InputBranch>,maxOutputs-1>,maxInputs> histories{};
public:
    void prepare(const Matrix&);
    InputBranch* get(unsigned input, unsigned index) const noexcept {
        return histories[input][index].get();
    }
};

namespace audition { class MusicDuck; class Ambience; }

class Mixer {
    struct Path {
        Timeline::Cursor cursor;
        const Timeline* branch = nullptr;
        Frame gain{};
        unsigned cursorSync = 0, filled = 0;
        void clearDelay() noexcept { cursorSync = filled = 0; }
        void delay(const Alignment&, unsigned input, std::span<Frame> part) noexcept;
    };
    std::array<Timeline, maxInputs> sources{};
    std::array<Channel, maxInputs> filters{};
    const InputBranches* branches;
    std::array<unsigned, maxInputs> activeBranches{};
    unsigned missingOutputs=0;
    std::array<std::array<Path, maxOutputs>, maxInputs> paths{};
    std::array<float, maxOutputs> limiter{};
    fx::Engine effects;
    std::array<Frame, Timeline::capacity> scratch{};
    Matrix mix{};
    Meters meters{};
    void resetOutput(unsigned output) noexcept;
    void resetInput(unsigned input, bool clearBus) noexcept;
    void separate(unsigned input, const Matrix& next, unsigned fresh) noexcept;
    void captureBranches(unsigned input, std::span<const Frame> frames) noexcept;
    // Copy the just-processed rack's compressor readings into meters, and
    // drop the readings of a cleared rack. Audio thread only.
    void recordFxCompressor(fx::Rack rack) noexcept;
    void clearFxCompressor(fx::Rack rack) noexcept;
    void clearLocal(fx::Rack before, fx::Rack after, std::uint16_t mask) noexcept;
    struct Preview {
        audition::MusicDuck* controller;
        std::span<audition::Ambience* const> returns;
        bool valid = true;
    };
    template<bool preview> void renderBlock(unsigned output, std::span<Frame> frames,
                                            Preview* controls) noexcept;
public:
    // Live controllers prepare storage before publishing each plan.
    // A fixed, isolated render can omit it.
    explicit Mixer(const InputBranches* storage=nullptr) : branches(storage) { limiter.fill(1); }
    void apply(const Matrix& next) noexcept;
    void inspect(unsigned selection) noexcept {
        if (meters.capture.selection != selection) meters.capture = {selection};
    }
    void discontinuity(unsigned input) noexcept;
    // Natural EOF follows an explicit silence drain. Unlike a hard stop,
    // it does not invalidate effects shared with other inputs on a bus.
    unsigned tailFrames(unsigned input) const noexcept;
    void finishInput(unsigned input) noexcept { resetInput(input,false); }
    void disconnectOutput(unsigned output) noexcept;
    void replacePort(unsigned slot, bool output) noexcept;
    void capture(unsigned input, std::span<const Frame> frames) noexcept;
    void render(unsigned output, std::span<Frame> frames) noexcept;
    // Only a private Interview render supplies this state. A route mismatch
    // yields silence and false, never an unguarded render.
    bool renderDucked(unsigned output, std::span<Frame> frames, audition::MusicDuck& controller) noexcept;
    bool renderPreview(unsigned output, std::span<Frame> frames, audition::MusicDuck* controller,
                       audition::Ambience* room, audition::Ambience* echo = nullptr,
                       audition::Ambience* early = nullptr) noexcept;
    Meters readMeters() noexcept {
        const auto snapshot = meters;
        meters = {};
        return snapshot;
    }
};

class ProgrammeMeter;
// An isolated, in-memory test source. Never exposed as a device in the real graph.
class Probe {
    std::array<double, maxInputs> phase{};
    std::uint64_t clock = 0;
public:
    // Reuse the caller's period buffer. Every frame is overwritten before capture.
    void feed(Mixer& mixer, unsigned inputs, std::span<Frame,period> block) noexcept;
    void tick(Mixer& mixer, unsigned inputs, unsigned outputs, unsigned selected = maxOutputs,
              std::span<Frame> tap = {}, ProgrammeMeter* programme = nullptr) noexcept;
};
} // namespace fw
