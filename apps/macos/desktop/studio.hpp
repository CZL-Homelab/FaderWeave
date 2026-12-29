// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#import <AppKit/AppKit.h>
#include "hotkeys.hpp"
#include "page.hpp"
#include "panel_meters.hpp"
#include "studio_bridge.hpp"

@class FWEvents;

namespace fw::desktop {

// Adds the save dialog and system shortcuts to the shared bridge. The Hydra
// observer stays unavailable, and the interface hides it.
class MacBridge final : public StudioBridge {
public:
    MacBridge(Sender reply, Platform services, NSWindow* owner, Hotkeys& shortcuts, bool isolated)
        : StudioBridge(std::move(reply), services, isolated), window(owner), keys(shortcuts) {}
    void press(const std::wstring& label) { trigger(label, false); }
protected:
    bool canReview() const noexcept override;
    RecordChoice reviewRecording(unsigned slot, bool probe, bool zh) noexcept override;
    void bindKeys(const std::vector<std::wstring>& labels) override { keys.bind(labels); }
    void releaseKeys() noexcept override { keys.release(); }
    std::vector<std::wstring> activeKeys() const override { return keys.active(); }
    unsigned keyCount() const noexcept override { return keys.count(); }
private:
    NSWindow* const window;
    Hotkeys& keys;
    bool reviewing = false;
};

// A window that holds one page and reports when it closes or stops being visible.
class Frame {
public:
    Frame(NSString* title, NSSize size, NSSize least, bool concealed);
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    void show(WKWebView* view);
    void present();
    // False while minimized, hidden or completely covered by other windows.
    bool visible() const;

    NSWindow* const window;
    FWEvents* const events;
private:
    const bool concealed; // Automated tests stay out of the user's sight.
};

class Studio {
public:
    struct Options {
        StudioBridge::Platform platform;
        Hotkeys::System keys = Hotkeys::carbon;
        WKWebsiteDataStore* store = nil;
        bool isolated = false;  // The hidden self-test. No devices, dialogs or shortcuts.
        bool concealed = false; // Any automated test.
        std::function<void(int)> finished; // Once, from the run loop.
    };
    explicit Studio(Options options);
    ~Studio();
    Studio(const Studio&) = delete;
    Studio& operator=(const Studio&) = delete;

    void begin();
    void present() { if (!closing) main.present(); }
    void stop();     // Also before sleep. Audio never resumes on its own.
    void shutdown(); // Close audio and finish the recording before the program exits.

    Page& document() { return page; }
    Page* padDocument() { return pad ? &pad->page : nullptr; }
    void closePad() { if (pad) [pad->frame.window close]; }
    Hotkeys& shortcuts() { return keys; }
    NSMenu* statusMenu() const { return status.menu; }
private:
    struct Pad {
        Frame frame;
        Page page;
    };
    void finish(int code);
    void receive(const std::wstring& json);
    void control(const std::wstring& text);
    void openPad();
    void receivePad(const std::wstring& json);
    void forward(const std::wstring& text);
    void background(bool value);
    void act(const std::function<void()>& action);
    void later(std::function<void()> action);
    void refresh();
    void schedule(unsigned milliseconds);
    void updateMenus();
    void updateStatus();
    bool padActive() const { return pad && (options.concealed || pad->frame.visible()); }

    const Options options;
    const std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    bool hidden = false, closing = false, testingPad = false;
    PanelMeters padMeters;
    Frame main;
    Hotkeys keys;
    MacBridge bridge;
    Page page;
    std::unique_ptr<Pad> pad;
    NSTimer *clock = nil, *deadline = nil;
    unsigned interval = 0;
    id emergency = nil, sleep = nil, activity = nil;
    NSStatusItem* status = nil;
    int statusState = -1, menuState = -1;
};
} // namespace fw::desktop
