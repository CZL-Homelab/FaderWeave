// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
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

// Read-only plan-receipt view for freshness consumers. Unlike poll()
// this never clears swapTicket/swapFault/updated/meters, never
// retires sync storage and never joins a terminal worker, so a
// diagnostic freshness check cannot swallow events the owner's
// next poll() must deliver. Host/control thread only, like poll();
// the pump never calls it, so it adds no blocking to the pump.
// All four fields are read under one mutex hold and are therefore
// mutually consistent: a terminal report always pairs with epoch
// and serials 0, exactly as poll() reports them.
struct PlanReceiptSnapshot {
    Phase phase = Phase::idle;
    // Identity of the Session object that issued this snapshot.
    // Monotonic for the process, never reused and never
    // caller-supplied; freshness consumers compare it against a
    // token issued from the same Session object, not merely
    // against equal run/revision/binding values.
    std::uint64_t sessionId = 0;
    std::uint64_t runEpoch = 0;
    std::uint64_t planAccepted = 0;
    std::uint64_t planApplied = 0;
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
    // Plan receipt for the current run only. accepted is the serial of the
    // latest pending Matrix submission; applied is the serial whose
    // Mixer::apply has actually completed on the worker. 0 means unknown:
    // none yet, no live run to issue one, or the sequence is exhausted.
    // Applied may skip intermediate serials when submissions coalesce.
    // Terminal and start reset both to 0. Serials never wrap.
    std::uint64_t planAccepted = 0, planApplied = 0;
    // Native run epoch, issued by Session itself (never caller-supplied)
    // and independent of the run/revision/binding tokens owners present.
    // It is monotonic for the lifetime of one Session object and is
    // never reused: every genuine start hands out a fresh value, so a
    // restarted run that re-issues plan serial 1 still presents a
    // different epoch. 0 means unknown: no run yet, a terminal status,
    // or the epoch sequence is exhausted. An exhausted epoch fails
    // closed for freshness consumers only; the run itself still starts
    // and applies plans normally.
    std::uint64_t runEpoch = 0;
};

// Next receipt serial for a run, or 0 when the run can issue no more.
// Pure and boundary-testable: the caller holds the session mutex and
// assigns the return to the issued counter only when it is non-zero.
// 0 is reserved for "unknown"; at UINT64_MAX the sequence is exhausted
// for this run (flag set, no wrap to 1) and only a fresh start recovers.
inline std::uint64_t nextPlanSerial(std::uint64_t issued, bool& exhausted) noexcept {
    if (exhausted || issued == std::numeric_limits<std::uint64_t>::max()) {
        exhausted = true;
        return 0;
    }
    return issued + 1;
}

// Next run epoch for a Session object, or 0 when the lifetime sequence
// is exhausted. Pure and boundary-testable: the caller holds the
// session mutex and assigns the return to the issued counter only
// when it is non-zero. Unlike plan serials this counter is never
// reset by a start, a terminal status or a poll; at UINT64_MAX the
// sequence is exhausted for the life of the object (flag set, no
// wrap to 1) and every later start reports runEpoch 0.
inline std::uint64_t nextRunEpoch(std::uint64_t issued, bool& exhausted) noexcept {
    if (exhausted || issued == std::numeric_limits<std::uint64_t>::max()) {
        exhausted = true;
        return 0;
    }
    return issued + 1;
}

class Session {
    friend struct Simulation; // Snapshot the probe matrix under its mutex.
    std::uint64_t instanceId() const noexcept { return instanceId_; }
    static std::uint64_t nextInstanceId() noexcept {
        static std::atomic<std::uint64_t> counter{1};
        std::uint64_t current = counter.load(std::memory_order_relaxed);
        while (current != std::numeric_limits<std::uint64_t>::max()) {
            if (counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
                return current;
        }
        return 0; // Exhausted: freshness consumers fail closed.
    }
    const BackendFactory create;
    const std::uint64_t instanceId_; // 0 only when the sequence is exhausted.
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
    // Plan receipt state, all under mutex. issued is the last serial
    // handed out this run (UINT64_MAX once exhausted); pending is the
    // serial of `pending`; applied is the last serial the worker finished
    // applying. Exhaustion clears both receipts to unknown (0) and no
    // later submission in this run may reissue, backfill or wrap.
    // Never copy the serial separately from the Matrix it describes.
    std::uint64_t issuedPlanSerial = 0, pendingPlanSerial = 0, appliedPlanSerial = 0;
    bool planSerialExhausted = false;
    // Run epoch state, all under mutex. issuedRunEpoch is the last
    // epoch handed out for the lifetime of this object (UINT64_MAX
    // once exhausted); currentRunEpoch is the live run's epoch, or 0
    // when no run is live. Neither is ever reset on terminal or poll
    // joins: only the live value clears, so epochs are never reused.
    std::uint64_t issuedRunEpoch = 0, currentRunEpoch = 0;
    bool runEpochExhausted = false;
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
    explicit Session(BackendFactory factory = nullptr) : create(factory), instanceId_(nextInstanceId()) {}
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    void start(const Patch& patch, const Matrix& matrix, bool probe);
    std::uint64_t apply(const Matrix& matrix); // Issued receipt serial.
    // The effective plan, with DSP slots retained by replace(). Read-only
    // consumers (meter mapping) must use this, never the raw request.
    Matrix effectivePlan();
    bool supportsSwap() const noexcept { return backend && backend->exchangeService(); }
    bool replace(unsigned ticket, bool output, unsigned slot, const Device& candidate);
    bool measureProgramme(unsigned epoch);
    std::optional<Matrix> rehearsalPlan();
    void stop();
    Status poll();
    PlanReceiptSnapshot planReceiptSnapshot() noexcept;
    AppControl* application(unsigned i) noexcept { return backend && i < maxInputs ? backend->application(i) : nullptr; }
    MediaControl* player() noexcept { return backend ? backend->player() : nullptr; }
    bool startRecording(unsigned slot, std::unique_ptr<RecordSink> sink);
    void stopRecording() noexcept { recorder.stop(); }
    RecordStatus recordingStatus() noexcept { return recorder.poll(); }
    void inspect(unsigned selection) noexcept { diagnostic.store(selection,std::memory_order_relaxed); }
    void measureLoad(bool enabled) noexcept;
};
} // namespace fw
