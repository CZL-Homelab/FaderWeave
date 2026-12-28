// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "hydra.hpp"
#include "hotkeys.hpp"
#include "audio/record_file.hpp"
#include <functional>
#include <future>

namespace fw {

class Bridge {
public:
    using Sender = std::function<void(const wchar_t*)>;
    explicit Bridge(Sender reply, bool isolated = false) : publish(std::move(reply)), test(isolated) {}
    void request(std::wstring_view json) noexcept;
    void poll(bool background = false);
    void stop();
    void attach(HWND target) noexcept { window = target; }
    void key(WPARAM id, LPARAM packed);
    void trayToggle();
    bool recording() const noexcept { return takeRun && take.phase != RecordPhase::selecting; }
    unsigned recordingSlot() const noexcept { return takeSlot; }
    unsigned recordedFrames() const noexcept { return take.frames; }
    RecordError lastRecordError() const noexcept { return take.reason; }
    void stopRecording() noexcept;
    unsigned timer(bool background) const noexcept;
    bool active() const noexcept { return runId != 0; }
    bool running() const noexcept { return active() && last == Phase::running && !stopping; }
    bool probing() const noexcept { return running() && probe; }
    bool chinese() const noexcept { return zh; }
    unsigned registered() const noexcept { return keys.count(); }
    unsigned conflicts() const noexcept { return requested - keys.count(); }
    int muted() const noexcept { return running() && slot && !waiting ? int(isMuted) : -1; }
private:
    friend struct Simulation; // Isolated tests wire mock registrations to a probe.
    void trigger(std::wstring_view label, bool tray);
    void resetKeys() noexcept;
    void updateAudio();
    HWND window{};
    Hotkeys keys;
    Matrix current{};
    unsigned epoch = 0, serial = 0, waiting = 0, requested = 0, slot = 0;
    ULONGLONG deadline = 0;
    std::wstring toggle;
    bool stopping = false, probe = false, zh = true, isMuted = false, held = false;
    Sender publish;
    bool test = false;
    Session audio{createWasapi};
    void publishRecording(RecordStatus state);
    void pollRecording();
    RecordStatus take{};
    unsigned takeSlot = 0, takeRun = 0, assignedOutputs = 0;
    bool cancelReview = false, inReview = false;
    Hydra observer;
    std::future<Catalog> scanning;
    Catalog devices;
    unsigned runId = 0, lastRun = 0, version = 0, observing = 0;
    unsigned inputs = 0, outputs = 0;
    Phase last = Phase::idle;
};
} // namespace fw
