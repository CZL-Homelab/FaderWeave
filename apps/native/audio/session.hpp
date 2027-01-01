// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include "backend.hpp"
#include "programme.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace fw {

enum class Phase { idle, opening, running, closing, stopped, failed };

// Elapsed time spent servicing streams, including mixer work and driver
// calls, divided by elapsed wall time. This is not process CPU usage.
struct WorkerLoad {
    using Duration = std::chrono::steady_clock::duration;
    Duration busy{}, elapsed{};
    unsigned epoch = 0;

    void add(unsigned generation, Duration work, Duration window) noexcept {
        if (epoch != generation) *this = {{}, {}, generation};
        busy += work;
        elapsed += window;
    }
    double percent() const noexcept {
        if (elapsed <= Duration::zero()) return -1;
        return std::clamp(100.0 * static_cast<double>(busy.count()) / static_cast<double>(elapsed.count()), 0.0, 100.0);
    }
};

// Timing travels with the metering interval and resets on the same poll.
// Mixer::readMeters and the DSP-owned Meters stay independent of the session.
struct SessionMeters : Meters {
    WorkerLoad load{};
};

struct Status {
    Phase phase = Phase::idle;
    Fault fault = Fault::none;
    SessionMeters meters{};
    bool updated = false;
    unsigned buffer = 0;
    unsigned slot = 0;
    bool output = false;
    std::uint64_t captured = 0, rendered = 0;
    unsigned swapTicket = 0, unavailable = 0; // Bits 0..7 inputs, 8..15 outputs.
    Fault swapFault = Fault::none;
    ProgrammeReading programme{};
    std::uint32_t detail = 0; // Native error code, for diagnostics only.
};

class Session {
    friend struct Simulation; // Snapshot the probe matrix under its mutex.
    const BackendFactory create;
    std::unique_ptr<Backend> backend; // Absent during a silent test.
    std::atomic<bool> quit{false};
    // Hint only. External producers set it under mutex. Only the pump
    // clears the hint, under that same lock after a successful try-lock.
    std::atomic<bool> controlPending{false};
    std::atomic<unsigned> diagnostic{0};
    std::atomic<unsigned> loadEpoch{0}; // Odd while the local panel requests timing.
    std::condition_variable wake;
    std::thread worker;
    std::mutex mutex;
    Matrix pending{};
    std::array<std::unique_ptr<SyncBank>,maxOutputs> syncStorage;
    InputBranches branchStorage;
    void prepareStorage(const Matrix&);
    void attachAlignment() noexcept;
    Status report{};
    Recorder recorder;
    unsigned recordable = 0;
    struct PortChanges;
    struct Request {
        unsigned ticket = 0, slot = 0;
        bool output = false;
        Device candidate;
        std::chrono::steady_clock::time_point expires;
    };
    Request request;
    bool replacing = false;
    bool changed = false;
    bool meterChanged = false;
    std::unique_ptr<ProgrammeMeter> requestedMeter;

    void run(Patch patch, bool probe) noexcept;
    void cancel() noexcept;
public:
    // Without a factory, only the device-free silent test can run.
    explicit Session(BackendFactory factory = nullptr) : create(factory) {}
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    void start(const Patch& patch, const Matrix& matrix, bool probe);
    void apply(const Matrix& matrix);
    // The effective plan, with DSP slots retained by replace(). Read-only
    // consumers (meter mapping) must use this, never the raw request.
    Matrix effectivePlan();
    bool supportsSwap() const noexcept { return backend && backend->exchangeService(); }
    bool replace(unsigned ticket, bool output, unsigned slot, const Device& candidate);
    bool measureProgramme(unsigned epoch);
    std::optional<Matrix> rehearsalPlan();
    void stop();
    Status poll();
    AppControl* application(unsigned i) noexcept { return backend && i < maxInputs ? backend->application(i) : nullptr; }
    MediaControl* player() noexcept { return backend ? backend->player() : nullptr; }
    bool startRecording(unsigned slot, std::unique_ptr<RecordSink> sink);
    void stopRecording() noexcept { recorder.stop(); }
    RecordStatus recordingStatus() noexcept { return recorder.poll(); }
    void inspect(unsigned selection) noexcept { diagnostic.store(selection,std::memory_order_relaxed); }
    void measureLoad(bool enabled) noexcept;
};
} // namespace fw
