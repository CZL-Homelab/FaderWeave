// SPDX-License-Identifier: AGPL-3.0-only
// Drives the real window, fully transparent, with simulated devices and keys.
// It does not link the code that reaches real devices. Files stay in a
// temporary folder, and scenes are kept in memory.
#include "record_file.hpp"
#include "simulated.hpp"
#include "studio.hpp"
#include "text.hpp"
#include <filesystem>

using namespace fw;
using namespace fw::desktop;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
void pump(std::chrono::milliseconds time = 20ms) {
    for (const auto end = Clock::now() + time; Clock::now() < end;) @autoreleasepool {
        NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:.005]
                                               inMode:NSDefaultRunLoopMode dequeue:YES];
        if (event) [NSApp sendEvent:event];
    }
}
template<class Test> bool eventually(Test test, std::chrono::milliseconds limit = 10s) {
    for (const auto end = Clock::now() + limit; Clock::now() < end; pump()) if (test()) return true;
    return test();
}
id evaluate(Page& page, NSString* script) {
    const auto answer = std::make_shared<std::pair<bool, id>>();
    page.run(script, ^(id value) { *answer = {true, value}; });
    check(eventually([&] { return answer->first; }));
    return answer->second;
}
bool holds(Page& page, NSString* script) { return [evaluate(page, script) isEqual:@YES]; }
bool becomes(Page& page, NSString* script) {
    if (eventually([&] { return holds(page, script); })) return true;
    std::cerr << "Never true: " << script.UTF8String << '\n' << [[evaluate(page, @"document.body.innerText") description] UTF8String] << '\n';
    return false;
}
void click(Page& page, NSString* action) {
    check(becomes(page, [NSString stringWithFormat:@"(()=>{const e=document.querySelector('[data-action=\"%@\"]:enabled');"
        "if(e)e.click();return Boolean(e)})()", action]));
}
NSString* const idle = @"Boolean(document.querySelector('[data-action=\"probe\"]'))";
NSString* const live = @"Boolean(document.querySelector('.audio-state.on')?.parentElement.innerText.includes('Core Audio')"
    "&&/\\d+ smp/.test(document.querySelector('.audio-state').parentElement.innerText))";
NSString* mute(NSString* value) {
    return [NSString stringWithFormat:@"document.querySelector('.strip[data-id=\"in1\"] .mute').ariaPressed==='%@'", value];
}

void files() {
    char pattern[] = "/tmp/faderweave-test-XXXXXX";
    check(mkdtemp(pattern));
    const std::string root = pattern;
    const struct Clean { const std::string& path; ~Clean() { std::filesystem::remove_all(path); } } clean{root};
    const std::vector<std::uint8_t> header(44, 7), sound(6000, 9);
    const auto write = [&](const std::string& path) {
        const auto sink = waveFile(path);
        if (sink->open() != RecordError::none) return false;
        // The second batch is cut off, as after a full disk.
        return sink->append(header) && sink->append(sound) && sink->append(sound) && sink->seal(header, 6044);
    };
    check(write(root + "/take.wav") && std::filesystem::file_size(root + "/take.wav") == 6044);
    check(std::filesystem::status(root + "/take.wav").permissions() ==
        (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    check(waveFile(root + "/take.wav")->open() == RecordError::exists);
    std::filesystem::create_symlink(root + "/elsewhere.wav", root + "/link.wav");
    check(waveFile(root + "/link.wav")->open() == RecordError::exists && !std::filesystem::exists(root + "/elsewhere.wav"));
    for (const auto& path : {std::string("take2.wav"), root + "/take.mp3", root + "/absent/take.wav", root + "/.wav", std::string()})
        check(waveFile(path)->open() == RecordError::destination);
}

// A keyboard that never receives a real key.
struct Keyboard {
    static inline std::map<UInt32, std::pair<UInt32, UInt32>> held; // Registration to key and modifiers.
    static inline bool taken = false;
    static OSStatus install(UInt32 code, UInt32 modifiers, UInt32 id, EventHotKeyRef* out) {
        if (taken) return eventHotKeyExistsErr;
        held[id] = {code, modifiers};
        *out = reinterpret_cast<EventHotKeyRef>(static_cast<std::uintptr_t>(id));
        return noErr;
    }
    static OSStatus remove(EventHotKeyRef handle) {
        check(held.erase(static_cast<UInt32>(reinterpret_cast<std::uintptr_t>(handle))) == 1);
        return noErr;
    }
    static constexpr Hotkeys::System system{install, remove, false};
};

void chords() {
    std::wstring last;
    {
        Hotkeys keys(Keyboard::system, [&](const std::wstring& label) { last = label; });
        keys.bind({L"Ctrl+Shift+M", L"Ctrl+F9"});
        check(keys.count() == 2 && Keyboard::held.size() == 2);
        check(Keyboard::held.at(1) == std::pair(UInt32{kVK_ANSI_M}, UInt32{controlKey | shiftKey}));
        check(Keyboard::held.at(2) == std::pair(UInt32{kVK_F9}, UInt32{controlKey}));
        keys.press(2);
        check(last == L"Ctrl+F9");
        for (const auto* bad : {L"F8", L"Ctrl+M", L"Ctrl+Shift+S", L"Ctrl+Shift+Z", L"Ctrl+Shift+m", L"Ctrl+F4", L"Ctrl+F12", L""}) {
            bool refused = false;
            try { keys.bind({bad}); } catch (const std::invalid_argument&) { refused = true; }
            check(refused);
        }
        check(keys.count() == 2); // A refused list changes nothing.
        last.clear();
        keys.bind({L"Ctrl+Shift+1"});
        keys.press(1); // A late event for a released key.
        check(last.empty() && keys.active() == std::vector<std::wstring>{L"Ctrl+Shift+1"});
    }
    check(Keyboard::held.empty());
}

void boundaries(Page& page) {
    // Inline code, other origins and other documents stay out.
    evaluate(page, @"window.probe={};"
        "const s=document.createElement('script');s.textContent='window.probe.inline=true';document.head.append(s);"
        "try{probe.eval=new Function('return true')()}catch{probe.eval=false}"
        "for(const u of ['https://example.invalid/','file:///etc/hosts','faderweave://other/','/missing'])"
        "fetch(u).then(r=>{if(r.ok)probe.fetched=u}).catch(()=>{}).finally(()=>{probe.done=(probe.done??0)+1});"
        "navigator.mediaDevices?.getUserMedia({audio:true}).then(()=>{probe.mic=true}).catch(()=>{});"
        "window.open('https://example.invalid/');0");
    check(becomes(page, @"probe.done===4"));
    check(holds(page, @"!probe.inline&&!probe.eval&&!probe.fetched&&!probe.mic"));
    evaluate(page, @"location.href='https://example.invalid/';0");
    evaluate(page, @"location.href='/apps/studio/deck.html';0");
    pump(200ms);
    check([page.view().URL isEqual:Page::address(@"/")]);
    check(holds(page, @"faderweave.platform==='macos'&&!document.querySelector('[data-action=hydra]')"));
}

void assign(Page& page, NSString* slot, NSString* prefix, NSString* title) {
    check(becomes(page, [NSString stringWithFormat:@"(()=>{const s=document.querySelector('[data-slot=\"%@\"] select');"
        "const o=[...s?.options??[]].find(o=>o.value.startsWith('%@:')&&o.text.includes('%@'));"
        "if(!o)return false;s.value=o.value;s.dispatchEvent(new Event('change',{bubbles:true}));return true})()", slot, prefix, title]));
}
NSMenuItem* entry(Studio& studio, NSString* title) {
    for (NSMenuItem* item in studio.statusMenu().itemArray) if ([item.title isEqualToString:title]) return item;
    return nil;
}
void choose(NSMenuItem* item) { check(item && [NSApp sendAction:item.action to:item.target from:item]); }

SimulatedHal hal;

void mixing(Studio& studio) {
    auto& page = studio.document();
    auto& speaker = hal.devices[L"speaker"];
    const auto level = [&] {
        std::lock_guard lock(speaker.mutex);
        return speaker.heard.empty() || speaker.heard[0].size() < 24000 ? 0 : speaker.measure().first;
    };
    click(page, @"devices");
    assign(page, @"in1", @"i", @"Test mic");
    assign(page, @"bus.A1", @"o", @"Test speaker");
    click(page, @"apply-devices");
    click(page, @"route");
    const auto request = [&] {
        click(page, @"run-audio");
        click(page, @"confirm-start");
    };
    // macOS asks for the microphone. The user stops first, then refuses, then agrees.
    hal.access = Access::asking;
    request();
    check(eventually([&] { return hal.questions > 0; }));
    click(page, @"stop-engine");
    check(becomes(page, idle));
    hal.access = Access::denied;
    request();
    check(becomes(page, @"document.body.innerText.includes('隐私与安全性')"));
    check(!hal.open() && !studio.statusMenu());
    hal.access = Access::granted;
    const auto start = [&] {
        request();
        check(becomes(page, live));
    };
    start();
    check(eventually([&] { return level() > .05; }));
    check(studio.statusMenu() && !entry(studio, @"静音输入"));

    [NSApp postEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagFunction
        timestamp:0 windowNumber:page.view().window.windowNumber context:nil characters:@"\uF70B"
        charactersIgnoringModifiers:@"\uF70B" isARepeat:NO keyCode:kVK_F8] atStart:NO];
    check(becomes(page, idle));
    check(!hal.open() && !studio.statusMenu());

    // The control pad is optional. Closing it keeps the mix.
    start();
    click(page, @"deck");
    check(eventually([&] { return studio.padDocument() != nullptr; }));
    check(becomes(*studio.padDocument(), @"document.querySelectorAll('article').length>0"));
    evaluate(*studio.padDocument(), @"document.querySelector('[data-id=\"in1\"] [data-cmd=\"mute\"]').click();0");
    check(becomes(page, mute(@"true")));
    check(eventually([&] { return level() < .001; }));
    studio.closePad();
    check(eventually([&] { return !studio.padDocument(); }));
    check(holds(page, live));
    choose(entry(studio, @"停止混音"));
    check(becomes(page, idle));

    // Sleep stops audio. It stays stopped afterwards.
    start();
    [NSWorkspace.sharedWorkspace.notificationCenter postNotificationName:NSWorkspaceWillSleepNotification object:NSWorkspace.sharedWorkspace];
    check(becomes(page, idle));
    pump(200ms);
    check(holds(page, idle) && !hal.open());
    click(page, @"save");
    check(becomes(page, @"(()=>{const e=document.querySelector('#scene-title');if(e)e.value='Kept';return Boolean(e)})()"));
    click(page, @"save-scene");
    check(becomes(page, @"document.querySelector('.library').innerText.includes('Kept')"));
}

void globalKeys(Studio& studio) {
    auto& page = studio.document();
    const auto mark = [&](NSString* state) {
        return becomes(page, [NSString stringWithFormat:@"document.querySelector('.macro-cell')?.dataset.global==='%@'", state]);
    };
    const auto press = [&] { studio.shortcuts().press(Keyboard::held.empty() ? 0 : Keyboard::held.begin()->first); };
    const auto cancel = [&] { evaluate(page, @"document.querySelector('[data-action=\"cancel-panel\"]')?.click();0"); };
    evaluate(page, [NSString stringWithFormat:@"if(%@)document.querySelector('.strip[data-id=\"in1\"] .mute').click();0", mute(@"true")]);
    click(page, @"macros");
    click(page, @"macro-starter");
    click(page, @"macro-edit");
    evaluate(page, @"document.querySelector('#macro-key').dispatchEvent("
        "new KeyboardEvent('keydown',{key:'M',code:'KeyM',ctrlKey:true,shiftKey:true,bubbles:true}));0");
    check(holds(page, @"(()=>{const e=document.querySelector('#macro-global');e.click();return e.checked})()"));
    click(page, @"macro-save");
    cancel();
    pump(100ms);
    check(Keyboard::held.empty()); // Nothing is registered while stopped.

    click(page, @"probe");
    check(eventually([&] { return Keyboard::held.size() == 1; }));
    click(page, @"macros");
    check(mark(@"active"));
    press();
    check(becomes(page, mute(@"true")));
    check(eventually([&] { return entry(studio, @"取消输入静音") != nil; }));
    choose(entry(studio, @"取消输入静音"));
    check(becomes(page, mute(@"false")));
    cancel();
    click(page, @"stop-engine");
    check(becomes(page, idle));
    check(Keyboard::held.empty());

    // Another program owns the key. The button says so, and a retry asks again.
    Keyboard::taken = true;
    click(page, @"probe");
    click(page, @"macros");
    check(mark(@"busy"));
    Keyboard::taken = false;
    click(page, @"macro-retry");
    check(mark(@"active"));
    cancel();
}
} // namespace

int main() {
    const auto step = [](const char* name, const auto& test) { test(); std::cout << name << " passed\n" << std::flush; };
    step("Recording files", files);
    step("Shortcuts", chords);

    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    [NSApp finishLaunching];
    hal.listed = {{L"mic", L"Test mic", true, false}, {L"speaker", L"Test speaker", false, true}};
    hal.devices[L"mic"];
    hal.devices[L"speaker"];
    std::atomic<bool> stop{false};
    std::vector<std::thread> clocks;
    for (auto& [uid, device] : hal.devices) clocks.emplace_back([&, output = uid == L"speaker"] {
        for (auto next = Clock::now(); !stop; std::this_thread::sleep_until(next += 10ms)) {
            std::lock_guard lock(device.mutex);
            if (device.line) device.tick(output);
        }
    });
    int code = -1;
    {
        Studio studio({.platform = {[] { return createCoreAudio(hal); }, [] { return scanCoreAudio(hal); }}, .keys = Keyboard::system,
            .store = WKWebsiteDataStore.nonPersistentDataStore, .concealed = true, .finished = [&](int value) { code = value; }});
        studio.begin();
        check(becomes(studio.document(), idle));
        step("Boundaries", [&] { boundaries(studio.document()); });
        step("Mixing", [&] { mixing(studio); });
        step("Global keys", [&] { globalKeys(studio); });
        // Closing the window ends a running mix and everything it held.
        [studio.document().view().window close];
        check(eventually([&] { return code == 0; }));
    }
    check(Keyboard::held.empty() && !hal.open());
    stop = true;
    for (auto& clock : clocks) clock.join();
    std::cout << "Close passed\n";
}
