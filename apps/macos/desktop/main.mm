// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/coreaudio.hpp"
#include "studio.hpp"
#include <csignal>
#include <iostream>
#include <optional>

using fw::desktop::Studio;

@interface FWApp : NSObject <NSApplicationDelegate>
@end
@implementation FWApp {
@public
    std::optional<Studio> studio;
    int code;
}
- (void)applicationWillTerminate:(NSNotification*)note {
    // A dialog may still use the window, so end the audio and leave the rest to the exit.
    if (studio) studio->shutdown();
}
- (BOOL)applicationShouldHandleReopen:(NSApplication*)app hasVisibleWindows:(BOOL)visible {
    if (studio) studio->present();
    return NO;
}
- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)app { return YES; }
@end

namespace {
fw::Catalog scan() { return fw::scanCoreAudio(); }

// Opening the program again only brings its window forward.
bool presentOther() {
    NSString* name = NSBundle.mainBundle.bundleIdentifier;
    if (!name) return false;
    for (NSRunningApplication* other in [NSRunningApplication runningApplicationsWithBundleIdentifier:name]) {
        if (other.processIdentifier == getpid()) continue;
        [other activateWithOptions:NSApplicationActivateAllWindows];
        return true;
    }
    return false;
}
int run(bool test) {
    [NSApplication sharedApplication];
    if (!test && presentOther()) return 0;
    // The test has no Dock icon. Its window must still count as visible, or the page would run slowly.
    [NSApp setActivationPolicy:test ? NSApplicationActivationPolicyAccessory : NSApplicationActivationPolicyRegular];
    NSWindow.allowsAutomaticWindowTabbing = NO;
    FWApp* app = [[FWApp alloc] init];
    NSApp.delegate = app;
    app->studio.emplace(Studio::Options{
        .platform = {fw::createCoreAudio, scan},
        .store = test ? WKWebsiteDataStore.nonPersistentDataStore : WKWebsiteDataStore.defaultDataStore,
        .isolated = test,
        .concealed = test,
        .finished = [app, test](int code) {
            app->code = code;
            if (test) {
                [NSApp stop:nil];
                // The loop notices this only after another event.
                [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                    timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
                return;
            }
            if (code) {
                NSAlert* alert = [[NSAlert alloc] init];
                alert.messageText = @"FaderWeave  ·  织声台";
                alert.informativeText = [NSString stringWithFormat:@"界面已停止，音频引擎随之关闭。请重启织声台。（%d）\n"
                    "The interface stopped and audio was closed. Restart FaderWeave. (%d)", code, code];
                [alert runModal];
            }
            [NSApp terminate:nil];
        }});
    NSMutableArray* signals = [NSMutableArray array];
    for (const int number : {SIGTERM, SIGINT, SIGHUP}) {
        std::signal(number, SIG_IGN);
        dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, static_cast<uintptr_t>(number), 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(source, ^{ [NSApp terminate:nil]; });
        dispatch_resume(source);
        [signals addObject:source];
    }
    app->studio->begin();
    [NSApp run];
    app->studio.reset();
    std::cout << (app->code ? "Self-test failed at step " + std::to_string(app->code) : "Self-test passed") << '\n';
    return app->code;
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view option = argc == 2 ? argv[1] : "";
    const bool test = option == "--self-test";
    if (argc > 2 || (argc == 2 && !test)) {
        std::cerr << "Usage: FaderWeave [--self-test]\n";
        return 2;
    }
    @autoreleasepool {
        try { return run(test); }
        catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
}
