// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "studio_bridge.hpp"
#include "hydra.hpp"
#include "hotkeys.hpp"
#include "audio/record_file.hpp"

namespace fw {

Catalog scanDevices();

// Win32 dialogs, shortcuts and the Hydra observer around the shared bridge.
class Bridge final : public StudioBridge {
public:
    explicit Bridge(Sender reply, bool isolated = false)
        : StudioBridge(std::move(reply), {createWasapi, scanDevices}, isolated) {}
    void attach(HWND target) noexcept { window = target; }
    void key(WPARAM id, LPARAM packed) { trigger(keys.lookup(id, packed), false); }

protected:
    bool canReview() const noexcept override { return window != nullptr; }
    RecordChoice reviewRecording(unsigned busIndex, bool silent, bool chinese) noexcept override {
        return fw::reviewRecording(window, busIndex, silent, chinese);
    }
    void bindKeys(const std::vector<std::wstring>& labels) override { if (window) keys.replace(window, labels); }
    void releaseKeys() noexcept override { keys.clear(); }
    std::vector<std::wstring> activeKeys() const override { return keys.active(); }
    unsigned keyCount() const noexcept override { return keys.count(); }
    void observe(unsigned id, unsigned port, const std::wstring& code) override;
    void endObserve() noexcept override;
    void pollObserver() override;

private:
    friend struct Simulation; // Isolated tests wire mock registrations to a probe.
    HWND window{};
    Hotkeys keys;
    Hydra observer;
    unsigned observed = 0;
};
} // namespace fw
