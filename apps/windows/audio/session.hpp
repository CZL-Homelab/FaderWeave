// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/mixer.hpp"
#include "recorder.hpp"
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fw {

enum class Kind { empty, input, output, loopback, app };
struct Device {
    Kind kind = Kind::empty;
    std::wstring key, title, endpoint;
    DWORD pid = 0;
    std::uint64_t birth = 0;
};

using Catalog = std::vector<Device>;
Catalog enumerateDevices();

struct Patch {
    std::array<Device, maxInputs> inputs{};
    std::array<Device, maxOutputs> outputs{};
};

enum class Phase { idle, opening, running, closing, stopped, failed };
enum class Fault { none, init, capture, render, busy, permission, device, process, format, stream, stalled };

struct Status {
    Phase phase = Phase::idle;
    Fault fault = Fault::none;
    Meters meters{};
    bool updated = false;
    unsigned buffer = 0;
    unsigned slot = 0;
    bool output = false;
    std::uint64_t captured = 0, rendered = 0;
    HRESULT detail = S_OK;
};

class Session {
    friend struct Simulation; // Snapshot the probe matrix under its mutex.
    HANDLE quit = nullptr;
    std::thread worker;
    std::mutex mutex;
    Matrix pending{};
    Status report{};
    Recorder recorder;
    unsigned recordable = 0;
    bool changed = false;

    void run(Patch patch, bool probe) noexcept;
public:
    Session();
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
