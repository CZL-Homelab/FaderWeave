// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "backend.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace fw {

enum class Phase { idle, opening, running, closing, stopped, failed };

struct Status {
    Phase phase = Phase::idle;
    Fault fault = Fault::none;
    Meters meters{};
    bool updated = false;
    unsigned buffer = 0;
    unsigned slot = 0;
    bool output = false;
    std::uint64_t captured = 0, rendered = 0;
    std::uint32_t detail = 0; // Native error code, for diagnostics only.
};

class Session {
    friend struct Simulation; // Snapshot the probe matrix under its mutex.
    const BackendFactory create;
    std::unique_ptr<Backend> backend; // Absent during a silent test.
    std::atomic<bool> quit{false};
    std::condition_variable wake;
    std::thread worker;
    std::mutex mutex;
    Matrix pending{};
    Status report{};
    Recorder recorder;
    unsigned recordable = 0;
    bool changed = false;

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
    void stop();
    Status poll();
    bool startRecording(unsigned slot, std::unique_ptr<RecordSink> sink);
    void stopRecording() noexcept { recorder.stop(); }
    RecordStatus recordingStatus() noexcept { return recorder.poll(); }
};
} // namespace fw
