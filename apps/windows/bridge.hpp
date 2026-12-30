// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "studio_bridge.hpp"
#include "hydra.hpp"
#include "hotkeys.hpp"
#include "audio/record_file.hpp"

namespace fw {

Catalog scanDevices();
Playback readPlayback(const std::wstring& endpoint);

// Win32 dialogs, shortcuts and the Hydra observer around the shared bridge.
class Bridge final : public StudioBridge {
public:
    explicit Bridge(Sender reply, bool isolated = false)
        : StudioBridge(std::move(reply), {createWasapi, scanDevices, readPlayback}, isolated) {}
    void attach(HWND target) noexcept { window = target; }
    void key(WPARAM id, LPARAM packed) {
        const auto press = momentary.lookup(id,packed);
        if (!press.empty()) holdKey(press,true);
        else trigger(keys.lookup(id, packed), false);
    }

protected:
    bool canReview() const noexcept override { return window != nullptr; }
    bool canSwap() const noexcept override {
        return !test && window && IsWindowVisible(window) && !IsIconic(window) && GetForegroundWindow()==window;
    }
    RecordChoice reviewRecording(unsigned busIndex, bool silent, bool chinese) noexcept override {
        return fw::reviewRecording(window, busIndex, silent, chinese);
    }
    std::wstring reviewMedia(unsigned input, bool chineseLabel, std::wstring_view url) noexcept override;
    void bindKeys(const std::vector<std::wstring>& labels) override { if (window) keys.replace(window, labels); }
    bool bindHold(const std::vector<std::wstring>& labels) override {
        if (!window || test) return false;
        momentary.replace(window,labels);
        return momentary.count()==labels.size();
    }
    void releaseHold() noexcept override { momentary.clear(); }
    bool stillPressed(std::wstring_view label) const noexcept override {
        if (test) return true;
        const auto chord=Chord::parse(label);
        return chord.key && (GetAsyncKeyState(VK_CONTROL)&0x8000) && (GetAsyncKeyState(chord.key)&0x8000);
    }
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
    Hotkeys momentary{RegisterHotKey,UnregisterHotKey,true};
    Hydra observer;
    unsigned observed = 0;
};
} // namespace fw
