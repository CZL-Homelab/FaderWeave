// SPDX-License-Identifier: AGPL-3.0-only
#include "studio.hpp"
#include "record_file.hpp"
#include "self_test.hpp"
#include "panel_request.hpp"
#include "text.hpp"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <thread>

@interface FWEvents : NSObject <NSWindowDelegate>
@property(copy) void (^changed)(void);
@property(copy) void (^closed)(void);
@end
@implementation FWEvents
- (void)windowDidMiniaturize:(NSNotification*)note { if (self.changed) self.changed(); }
- (void)windowDidDeminiaturize:(NSNotification*)note { if (self.changed) self.changed(); }
- (void)windowDidChangeOcclusionState:(NSNotification*)note { if (self.changed) self.changed(); }
- (void)windowWillClose:(NSNotification*)note { if (self.closed) self.closed(); }
@end

// A menu item with its own action.
@interface FWItem : NSMenuItem
@property(copy) void (^run)(void);
@property(copy) BOOL (^allowed)(void);
@end
@implementation FWItem
- (void)perform:(id)sender { if (self.run) self.run(); }
- (BOOL)validateMenuItem:(NSMenuItem*)item { return !self.allowed || self.allowed(); }
@end

namespace fw::desktop {
namespace {
NSString* const source = @"https://github.com/CZL-Homelab/FaderWeave";

NSString* pick(bool zh, NSString* chinese, NSString* english) { return zh ? chinese : english; }

FWItem* item(NSString* title, NSString* key, void (^run)(void), BOOL (^allowed)(void) = nil) {
    FWItem* result = [[FWItem alloc] initWithTitle:title action:@selector(perform:) keyEquivalent:key];
    result.target = result;
    result.run = run;
    result.allowed = allowed;
    return result;
}
NSMenu* submenu(NSMenu* bar, NSString* title) {
    NSMenuItem* holder = [bar addItemWithTitle:title action:nil keyEquivalent:@""];
    holder.submenu = [[NSMenu alloc] initWithTitle:title];
    return holder.submenu;
}
NSWindow* create(NSString* title, NSSize size, NSSize least, bool concealed) {
    const auto area = NSScreen.mainScreen ? NSScreen.mainScreen.visibleFrame.size : size;
    const auto style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, std::min(size.width, area.width), std::min(size.height, area.height - 32))
                                                   styleMask:style backing:NSBackingStoreBuffered defer:YES];
    window.title = title;
    window.contentMinSize = least;
    window.releasedWhenClosed = NO;
    window.restorable = NO;
    window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    window.backgroundColor = [NSColor colorWithSRGBRed:16 / 255. green:18 / 255. blue:20 / 255. alpha:1];
    if (concealed) {
        window.alphaValue = 0;
        window.ignoresMouseEvents = YES;
    }
    [window center];
    return window;
}
} // namespace

bool MacBridge::canReview() const noexcept {
    return window.visible && !window.miniaturized && window.keyWindow && !window.attachedSheet && !reviewing;
}

RecordChoice MacBridge::reviewRecording(unsigned slot, bool probe, bool zh) noexcept {
    if (!canReview() || slot >= maxOutputs) return {nullptr, RecordError::unavailable};
    reviewing = true;
    const struct Done { bool& flag; ~Done() { flag = false; } } done{reviewing};
    try {
        @autoreleasepool {
            NSDateFormatter* stamp = [[NSDateFormatter alloc] init];
            stamp.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
            stamp.dateFormat = @"yyyyMMdd-HHmmss";
            NSSavePanel* save = NSSavePanel.savePanel;
            save.message = [NSString stringWithFormat:probe ?
                pick(zh, @"录制试运行合成信号 · 输出 %u · 仅新文件", @"Record synthetic test · Output %u · New file only") :
                pick(zh, @"录制本机混音 · 输出 %u · 仅新文件", @"Record live mix · Output %u · New file only"), slot + 1];
            save.prompt = pick(zh, @"开始录音", @"Start recording");
            save.allowedContentTypes = @[UTTypeWAV];
            save.nameFieldStringValue = [NSString stringWithFormat:@"FaderWeave-%@.wav", [stamp stringFromDate:NSDate.date]];
            save.directoryURL = [NSFileManager.defaultManager URLsForDirectory:NSMusicDirectory inDomains:NSUserDomainMask].firstObject;
            if ([save runModal] != NSModalResponseOK) return {};
            const char* path = save.URL.fileSystemRepresentation;
            if (!path) return {nullptr, RecordError::destination};
            return {waveFile(path), RecordError::none};
        }
    } catch (...) { return {nullptr, RecordError::unavailable}; }
}

Frame::Frame(NSString* title, NSSize size, NSSize least, bool hide)
    : window(create(title, size, least, hide)), events([[FWEvents alloc] init]), concealed(hide) {
    window.delegate = events;
}
Frame::~Frame() {
    window.delegate = nil;
    window.contentView = [[NSView alloc] init];
    [window close];
}
void Frame::show(WKWebView* view) {
    window.contentView = view;
    [window makeFirstResponder:view];
    if (concealed) [window orderFrontRegardless];
    else present();
}
void Frame::present() {
    if (concealed) return;
    [NSApp unhide:nil];
    if (window.miniaturized) [window deminiaturize:nil];
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}
bool Frame::visible() const { return !window.miniaturized && (window.occlusionState & NSWindowOcclusionStateVisible); }

Studio::Studio(Options setup)
    : options(std::move(setup)),
      main(@"FaderWeave  ·  织声台", {1480, 940}, {800, 560}, options.concealed),
      keys(options.keys, [this](const std::wstring& label) { act([&] { bridge.press(label); }); }),
      bridge([this](const wchar_t* json) { if (!closing) page.send(json); }, options.platform, main.window, keys, options.isolated),
      page(@"/", options.store, {
          .receive = [this](const std::wstring& json) { receive(json); },
          .ready = [this](bool ok) {
              if (!ok) return finish(13);
              if (options.isolated) return page.run(native(smoke));
              [deadline invalidate];
          },
          .crashed = [this] { finish(14); },
          .link = [this](NSURL* url) {
              if (!options.concealed && [url.absoluteString isEqualToString:source]) [NSWorkspace.sharedWorkspace openURL:url];
          }}) {
    main.events.closed = ^{ finish(0); };
    if (!options.concealed) main.events.changed = ^{ background(!main.visible()); };
    emergency = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent*(NSEvent* event) {
        constexpr auto chords = NSEventModifierFlagControl | NSEventModifierFlagShift | NSEventModifierFlagOption | NSEventModifierFlagCommand;
        if (event.keyCode != kVK_F8 || (event.modifierFlags & chords) || !bridge.active()) return event;
        if (!event.ARepeat) stop();
        return nil;
    }];
    sleep = [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceWillSleepNotification object:nil
        queue:nil usingBlock:^(NSNotification*) { stop(); }];
}

Studio::~Studio() {
    *alive = false;
    shutdown();
    main.events.closed = nil;
    main.events.changed = nil;
}

void Studio::begin() {
    deadline = [NSTimer scheduledTimerWithTimeInterval:35 repeats:NO block:^(NSTimer*) { finish(16); }];
    updateMenus();
    main.show(page.view());
    page.begin();
}
void Studio::stop() {
    if (closing) return;
    bridge.stop();
    refresh();
}
void Studio::finish(int code) {
    if (closing) return;
    shutdown();
    // The caller may be inside a callback of an object that ends with this one.
    const auto done = options.finished;
    if (done) dispatch_async(dispatch_get_main_queue(), ^{ done(code); });
}
void Studio::shutdown() {
    if (closing) return;
    closing = true;
    [clock invalidate];
    [deadline invalidate];
    clock = deadline = nil;
    if (emergency) [NSEvent removeMonitor:emergency];
    if (sleep) [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:sleep];
    emergency = sleep = nil;
    if (status) [NSStatusBar.systemStatusBar removeStatusItem:status];
    status = nil;
    bridge.stop();
    // Bounded, because a driver or drive may never answer.
    for (int i = 0; i < 600 && (bridge.active() || bridge.recording()); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        try { bridge.poll(true); } catch (...) { break; }
    }
    if (activity) [NSProcessInfo.processInfo endActivity:activity];
    activity = nil;
}

void Studio::receive(const std::wstring& json) {
    if (closing) return;
    if (json.starts_with(L'"')) return control(textMessage(json));
    bridge.request(json);
    if (options.isolated && testingPad && json.find(LR"("action":"mix")") != std::wstring::npos) {
        testingPad = false;
        background(false);
    }
    if (options.isolated && hidden && bridge.muted() == 1) background(false);
    refresh();
}
void Studio::control(const std::wstring& text) {
    if (text == L"open-deck") openPad();
    else if (text == L"reveal-studio" && !options.isolated && !options.concealed && bridge.running() && padActive()) present();
    else if (text.starts_with(L"deck-watch:") && padMeters.receive(text, padActive())) refresh();
    else if (text.starts_with(L"deck:") && text.size() <= 16384) {
        if (padActive()) pad->page.sendText(text.substr(5));
    } else if (options.isolated && text == L"test-tray-toggle" && bridge.probing() && bridge.muted() == 0) {
        background(true);
        act([this] { bridge.trayToggle(); });
    } else if (options.isolated && text.starts_with(L"self-test-") && text.size() == 11) {
        const int step = text.back() - L'0';
        finish(step == 0 ? 0 : 20 + step);
    }
}

void Studio::openPad() {
    if (pad) return pad->frame.present();
    pad.reset(new Pad{{@"FaderWeave  ·  Control pad  /  副屏控制", {424, 880}, {342, 405}, options.concealed},
        {@"/apps/studio/deck.html", options.store, {
            .receive = [this](const std::wstring& json) { receivePad(json); },
            .ready = [this](bool ok) {
                if (!ok) return closePad();
                if (options.isolated) pad->page.run(native(padSmoke));
            },
            .crashed = [this] { closePad(); },
            .link = {}}}});
    if (!options.concealed) pad->frame.events.changed = ^{
        forward(padActive() ? L"ready" : L"off");
        refresh();
    };
    pad->frame.events.closed = ^{
        // AppKit still uses the window during this call.
        later([this] {
            pad.reset();
            forward(L"off");
            refresh();
        });
    };
    pad->frame.show(pad->page.view());
    pad->page.begin();
}
// The renderer validates small, revision-bound requests against the live mix.
void Studio::receivePad(const std::wstring& json) {
    const auto text = textMessage(json);
    if (closing || !padActive()) return;
    const bool ready = text == L"ready";
    if (options.isolated && ready && bridge.probing() && !hidden) {
        testingPad = true;
        background(true);
    }
    if (ready || (bridge.running() && fw::panelRequest(text))) forward(text);
    refresh();
}
void Studio::forward(const std::wstring& text) {
    if (text == L"off") padMeters.reset();
    if (!closing) page.sendText(L"control:" + text);
}

void Studio::background(bool value) {
    hidden = value;
    refresh();
}
void Studio::act(const std::function<void()>& action) {
    if (closing) return;
    try {
        action();
        refresh();
    } catch (...) { finish(15); }
}
void Studio::later(std::function<void()> action) {
    const auto guard = alive;
    dispatch_async(dispatch_get_main_queue(), ^{ if (*guard) action(); });
}
void Studio::refresh() {
    if (closing) return;
    updateMenus();
    updateStatus();
    // Without a visible window, macOS would slow the timers down. A muted input
    // must still be confirmed in time. Released as soon as the mix ends.
    if (bridge.active() && !activity)
        activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep reason:@"Mixing"];
    else if (!bridge.active() && activity) {
        [NSProcessInfo.processInfo endActivity:activity];
        activity = nil;
    }
    schedule(padMeters.interval(bridge.timer(hidden), padActive()));
}
void Studio::schedule(unsigned milliseconds) {
    if (interval == milliseconds) return;
    interval = milliseconds;
    [clock invalidate];
    clock = nil;
    if (!milliseconds) return;
    clock = [NSTimer timerWithTimeInterval:milliseconds / 1000. repeats:YES block:^(NSTimer*) {
        act([this] { bridge.poll(hidden && !padMeters.watching(padActive())); });
    }];
    clock.tolerance = milliseconds / 10000.;
    // Also while a menu or the save dialog is open.
    [NSRunLoop.mainRunLoop addTimer:clock forMode:NSRunLoopCommonModes];
}

void Studio::updateMenus() {
    const bool zh = bridge.chinese();
    if (options.concealed || menuState == zh) return;
    menuState = zh;
    NSMenu* bar = [[NSMenu alloc] init];
    NSMenu* app = submenu(bar, @"FaderWeave");
    [app addItemWithTitle:pick(zh, @"关于织声台", @"About FaderWeave") action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [app addItem:NSMenuItem.separatorItem];
    [app addItemWithTitle:pick(zh, @"隐藏织声台", @"Hide FaderWeave") action:@selector(hide:) keyEquivalent:@"h"];
    [app addItemWithTitle:pick(zh, @"隐藏其他", @"Hide Others") action:@selector(hideOtherApplications:) keyEquivalent:@"h"]
        .keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [app addItem:NSMenuItem.separatorItem];
    [app addItemWithTitle:pick(zh, @"退出织声台", @"Quit FaderWeave") action:@selector(terminate:) keyEquivalent:@"q"];
    // Text fields need these commands.
    NSMenu* edit = submenu(bar, pick(zh, @"编辑", @"Edit"));
    [edit addItemWithTitle:pick(zh, @"撤销", @"Undo") action:@selector(undo:) keyEquivalent:@"z"];
    [edit addItemWithTitle:pick(zh, @"重做", @"Redo") action:@selector(redo:) keyEquivalent:@"Z"];
    [edit addItem:NSMenuItem.separatorItem];
    [edit addItemWithTitle:pick(zh, @"剪切", @"Cut") action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:pick(zh, @"拷贝", @"Copy") action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:pick(zh, @"粘贴", @"Paste") action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:pick(zh, @"全选", @"Select All") action:@selector(selectAll:) keyEquivalent:@"a"];
    NSMenu* mix = submenu(bar, pick(zh, @"混音", @"Mix"));
    [mix addItem:item(pick(zh, @"停止混音", @"Stop Mix"), @".", ^{ stop(); }, ^BOOL { return bridge.active(); })];
    NSMenu* windows = submenu(bar, pick(zh, @"窗口", @"Window"));
    [windows addItemWithTitle:pick(zh, @"最小化", @"Minimize") action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    // Closing the main window ends the mix, so it has no shortcut.
    [windows addItem:item(pick(zh, @"关闭副屏控制", @"Close Control Pad"), @"w", ^{ closePad(); }, ^BOOL { return pad != nullptr; })];
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = windows;
}

// The icon is present only during a run.
void Studio::updateStatus() {
    if (options.isolated) return;
    const bool running = bridge.running(), probe = bridge.probing(), take = bridge.recording(), zh = bridge.chinese();
    const int input = bridge.muted(); // Negative without one clear input to mute.
    const int next = running | probe << 1 | take << 2 | zh << 3 | (input + 1) << 4;
    if (next == statusState) return;
    statusState = next;
    if (!running) {
        if (status) [NSStatusBar.systemStatusBar removeStatusItem:status];
        status = nil;
        return;
    }
    if (!status) {
        status = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        if (options.concealed) status.visible = NO;
    }
    NSString* mode = probe ? pick(zh, @"静音试运行", @"Silent test") : pick(zh, @"混音中", @"Mixing");
    if (take) mode = [mode stringByAppendingString:@" · REC"];
    NSString* tip = [NSString stringWithFormat:@"%@ · %@%@", pick(zh, @"织声台", @"FaderWeave"), mode,
        input < 0 ? @"" : input ? pick(zh, @" · 输入已静音", @" · Input muted") : pick(zh, @" · 输入未静音", @" · Input unmuted")];
    status.button.image = [NSImage imageWithSystemSymbolName:take ? @"record.circle" : input == 1 ? @"mic.slash" : @"slider.vertical.3"
                                    accessibilityDescription:tip];
    status.button.toolTip = tip;

    NSMenu* menu = [[NSMenu alloc] init];
    [menu addItemWithTitle:mode action:nil keyEquivalent:@""];
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItem:item(pick(zh, @"打开织声台", @"Open FaderWeave"), @"", ^{ present(); })];
    if (input >= 0)
        [menu addItem:item(input ? pick(zh, @"取消输入静音", @"Unmute Studio Input") : pick(zh, @"静音输入", @"Mute Studio Input"), @"",
            ^{ act([this] { bridge.trayToggle(); }); })];
    if (take) [menu addItem:item(pick(zh, @"停止录音", @"Stop Recording"), @"", ^{ act([this] { bridge.stopRecording(); }); })];
    [menu addItem:item(probe ? pick(zh, @"结束试运行", @"Stop Test") : pick(zh, @"停止混音", @"Stop Mix"), @"", ^{ stop(); })];
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:pick(zh, @"退出织声台", @"Quit FaderWeave") action:@selector(terminate:) keyEquivalent:@""];
    status.menu = menu;
}
} // namespace fw::desktop
