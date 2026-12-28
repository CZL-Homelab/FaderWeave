// SPDX-License-Identifier: AGPL-3.0-only
// The only file that talks to Core Audio devices.
#include "coreaudio.hpp"
#include "text.hpp"
#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <CoreAudio/CoreAudio.h>
#include <cstddef>
#include <sys/sysctl.h>
#include <thread>
#include <unistd.h>

namespace fw {
namespace {
using namespace std::chrono_literals;
constexpr auto global = kAudioObjectPropertyScopeGlobal;
NSString* const prefix = @"io.github.czl_homelab.FaderWeave.";

void require(OSStatus status) {
    if (!status) return;
    Fault fault = Fault::none; // Let the session name the stage.
    switch (status) {
    case kAudioHardwareBadDeviceError: case kAudioHardwareBadObjectError: case kAudioHardwareBadStreamError:
    case kAudioHardwareNotRunningError: fault = Fault::device; break;
    case kAudioDevicePermissionsError: fault = Fault::busy; break; // Another program owns the device.
    case kAudioDeviceUnsupportedFormatError: fault = Fault::format; break;
    default: break;
    }
    throw Failure{fault, static_cast<std::uint32_t>(status)};
}
constexpr AudioObjectPropertyAddress at(AudioObjectPropertySelector selector, AudioObjectPropertyScope scope = global) {
    return {selector, scope, kAudioObjectPropertyElementMain};
}
template<class T> T get(AudioObjectID object, AudioObjectPropertyAddress address) {
    T value{};
    UInt32 size = sizeof(T);
    require(AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value));
    return value;
}
template<class T> std::vector<T> list(AudioObjectID object, AudioObjectPropertyAddress address) {
    UInt32 size = 0;
    require(AudioObjectGetPropertyDataSize(object, &address, 0, nullptr, &size));
    std::vector<T> items(size / sizeof(T));
    if (size) require(AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, items.data()));
    items.resize(size / sizeof(T)); // The list may have become shorter.
    return items;
}
template<class T, class Key> T translate(AudioObjectPropertySelector selector, Key key) {
    const auto address = at(selector);
    T value{};
    UInt32 size = sizeof(T);
    require(AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(key), &key, &size, &value));
    return value;
}

NSString* name(AudioObjectID object, AudioObjectPropertySelector selector) {
    return CFBridgingRelease(get<CFStringRef>(object, at(selector)));
}

AudioObjectID find(const std::wstring& uid) {
    const auto id = translate<AudioObjectID>(kAudioHardwarePropertyTranslateUIDToDevice, (__bridge CFStringRef)native(uid));
    if (id == kAudioObjectUnknown || !get<UInt32>(id, at(kAudioDevicePropertyDeviceIsAlive))) throw Fault::device;
    return id;
}
std::uint64_t birth(pid_t pid) {
    int query[]{CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    kinfo_proc info{};
    std::size_t size = sizeof(info);
    if (sysctl(query, 4, &info, &size, nullptr, 0) || !size) return 0;
    const auto start = info.kp_proc.p_starttime;
    return static_cast<std::uint64_t>(start.tv_sec) * 1'000'000 + static_cast<std::uint64_t>(start.tv_usec);
}
// All streams of one direction, which must carry the mixable float format.
unsigned channels(AudioObjectID id, AudioObjectPropertyScope scope) {
    unsigned total = 0;
    for (const auto stream : list<AudioObjectID>(id, at(kAudioDevicePropertyStreams, scope))) {
        const auto format = get<AudioStreamBasicDescription>(stream, at(kAudioStreamPropertyVirtualFormat));
        if (format.mFormatID != kAudioFormatLinearPCM || !(format.mFormatFlags & kAudioFormatFlagIsFloat) ||
            format.mBitsPerChannel != 32) throw Fault::format;
        total += format.mChannelsPerFrame;
    }
    return total;
}

class SystemPort final : public Port {
    const std::shared_ptr<Line> line;
    const dispatch_queue_t queue = dispatch_queue_create("FaderWeave.devices", DISPATCH_QUEUE_SERIAL);
    AudioObjectPropertyScope scope = kAudioObjectPropertyScopeInput;
    AudioObjectID device = kAudioObjectUnknown, tap = kAudioObjectUnknown, aggregate = kAudioObjectUnknown;
    AudioDeviceIOProcID callback = nullptr;
    bool started = false;
    dispatch_source_t exit = nil;
    struct Watch {
        AudioObjectID object;
        AudioObjectPropertyAddress address;
        AudioObjectPropertyListenerBlock block;
    };
    std::vector<Watch> watches;

    // Blocks share ownership of the line, because one may still run while this closes.
    void watch(AudioObjectID object, AudioObjectPropertyAddress address, Line::Notice notice) {
        const auto target = line;
        AudioObjectPropertyListenerBlock block = ^(UInt32, const AudioObjectPropertyAddress*) { target->notify(notice); };
        require(AudioObjectAddPropertyListenerBlock(object, &address, queue, block));
        watches.push_back({object, address, block});
    }
    void follow(const Device& app) {
        const auto pid = static_cast<pid_t>(app.pid);
        const auto target = line;
        exit = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, app.pid, DISPATCH_PROC_EXIT, queue);
        if (!exit) throw Fault::process;
        dispatch_source_set_event_handler(exit, ^{ target->notify(Line::Notice::lost); });
        dispatch_resume(exit);
        // Compare after watching, so that a reused process ID cannot slip in between.
        if (pid == getpid() || !app.birth || birth(pid) != app.birth) throw Fault::process;
    }
    // A tap reads what programs play without a driver and leaves their sound on.
    void listen(CATapDescription* description) {
        description.name = @"FaderWeave";
        description.UUID = NSUUID.UUID;
        description.privateTap = YES;
        description.muteBehavior = CATapUnmuted;
        // Never continue with a later process of the same program.
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *)) description.processRestoreEnabled = NO;
#endif
        require(AudioHardwareCreateProcessTap(description, &tap));
        // Only a private aggregate device can read a tap. No other program sees it.
        NSDictionary* composition = @{
            @kAudioAggregateDeviceNameKey: @"FaderWeave",
            @kAudioAggregateDeviceUIDKey: [prefix stringByAppendingString:NSUUID.UUID.UUIDString],
            @kAudioAggregateDeviceIsPrivateKey: @YES,
            @kAudioAggregateDeviceSubDeviceListKey: @[],
            @kAudioAggregateDeviceTapListKey: @[@{@kAudioSubTapUIDKey: description.UUID.UUIDString}]
        };
        require(AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)composition, &aggregate));
        device = aggregate;
        // Its streams can appear shortly after the call returns.
        for (int i = 0; !channels(device, scope); ++i) {
            if (i == 100) throw Fault::format;
            std::this_thread::sleep_for(10ms);
        }
    }
    void shorten() {
        const auto address = at(kAudioDevicePropertyBufferFrameSize);
        const auto range = get<AudioValueRange>(device, at(kAudioDevicePropertyBufferFrameSizeRange));
        const auto current = get<UInt32>(device, address);
        const UInt32 wanted = preferredCycle(get<Float64>(device, at(kAudioDevicePropertyNominalSampleRate)), current,
            static_cast<unsigned>(range.mMinimum), static_cast<unsigned>(range.mMaximum));
        // This size belongs to our process. Other programs keep their own.
        if (wanted != current) require(AudioObjectSetPropertyData(device, &address, 0, nullptr, sizeof(wanted), &wanted));
    }
    // A headset has both directions. Playing to it must not open its microphone.
    void isolate() {
        const auto other = scope == kAudioObjectPropertyScopeInput ? kAudioObjectPropertyScopeOutput : kAudioObjectPropertyScopeInput;
        const auto count = list<AudioObjectID>(device, at(kAudioDevicePropertyStreams, other)).size();
        if (!count) return;
        const auto size = offsetof(AudioHardwareIOProcStreamUsage, mStreamIsOn) + count * sizeof(UInt32);
        std::vector<std::uint64_t> memory(size / sizeof(std::uint64_t) + 1); // Zero turns a stream off.
        auto* usage = reinterpret_cast<AudioHardwareIOProcStreamUsage*>(memory.data());
        usage->mIOProc = reinterpret_cast<void*>(callback);
        usage->mNumberStreams = static_cast<UInt32>(count);
        const auto address = at(kAudioDevicePropertyIOProcStreamUsage, other);
        require(AudioObjectSetPropertyData(device, &address, 0, nullptr, static_cast<UInt32>(size), usage));
    }
    void open(const Device& source) {
        if (source.kind == Kind::app) {
            follow(source);
            const auto process = translate<AudioObjectID>(kAudioHardwarePropertyTranslatePIDToProcessObject, static_cast<pid_t>(source.pid));
            if (process == kAudioObjectUnknown) throw Fault::process;
            listen([[CATapDescription alloc] initStereoMixdownOfProcesses:@[@(process)]]);
        } else {
            const auto endpoint = find(source.endpoint);
            watch(endpoint, at(kAudioDevicePropertyDeviceIsAlive), Line::Notice::lost);
            if (source.kind == Kind::loopback) {
                // Leave out our own sound, which could feed back.
                const auto self = translate<AudioObjectID>(kAudioHardwarePropertyTranslatePIDToProcessObject, getpid());
                if (self == kAudioObjectUnknown) throw Fault::init;
                listen([[CATapDescription alloc] initExcludingProcesses:@[@(self)]
                                                           andDeviceUID:native(source.endpoint) withStream:0]);
            } else {
                device = endpoint;
                if (source.kind == Kind::output) scope = kAudioObjectPropertyScopeOutput;
            }
        }
        shorten();
        watch(kAudioObjectSystemObject, at(kAudioHardwarePropertyServiceRestarted), Line::Notice::lost);
        watch(device, at(kAudioDevicePropertyNominalSampleRate), Line::Notice::changed);
        watch(device, at(kAudioDevicePropertyStreamConfiguration, scope), Line::Notice::changed);
        watch(device, at(kAudioDevicePropertyIOStoppedAbnormally), Line::Notice::stopped);
        const auto target = line;
        const bool output = scope == kAudioObjectPropertyScopeOutput;
        require(AudioDeviceCreateIOProcIDWithBlock(&callback, device, nullptr,
            ^(const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp*, AudioBufferList* out, const AudioTimeStamp*) {
                if (output) target->play(*out);
                else target->capture(*in);
            }));
        isolate();
    }
    void close() noexcept {
        if (started) AudioDeviceStop(device, callback);
        if (callback) AudioDeviceDestroyIOProcID(device, callback);
        for (const auto& item : watches) AudioObjectRemovePropertyListenerBlock(item.object, &item.address, queue, item.block);
        if (exit) dispatch_source_cancel(exit);
        if (aggregate != kAudioObjectUnknown) AudioHardwareDestroyAggregateDevice(aggregate);
        if (tap != kAudioObjectUnknown) AudioHardwareDestroyProcessTap(tap);
    }
public:
    SystemPort(const Device& source, std::shared_ptr<Line> target) : line(std::move(target)) {
        @autoreleasepool {
            try { open(source); }
            catch (...) { close(); throw; }
        }
    }
    ~SystemPort() override { @autoreleasepool { close(); } }

    Layout layout() const override {
        Layout result;
        result.rate = get<Float64>(device, at(kAudioDevicePropertyNominalSampleRate));
        result.cycle = get<UInt32>(device, at(kAudioDevicePropertyBufferFrameSize));
        result.channels = channels(device, scope);
        if (result.channels > 1) {
            result.right = 1;
            // Interfaces with many channels name the pair to use. It counts from one.
            const auto pair = at(kAudioDevicePropertyPreferredChannelsForStereo, scope);
            std::array<UInt32, 2> chosen{};
            UInt32 size = sizeof(chosen);
            if (!AudioObjectGetPropertyData(device, &pair, 0, nullptr, &size, chosen.data()) && size == sizeof(chosen) &&
                chosen[0] && chosen[1] && std::max(chosen[0], chosen[1]) <= result.channels) {
                result.left = chosen[0] - 1;
                result.right = chosen[1] - 1;
            }
        }
        return result;
    }
    void start() override {
        require(AudioDeviceStart(device, callback));
        started = true;
    }
};

class SystemHal final : public Hal {
public:
    std::vector<Endpoint> endpoints() override {
        @autoreleasepool {
            std::vector<Endpoint> result;
            for (const auto id : list<AudioObjectID>(kAudioObjectSystemObject, at(kAudioHardwarePropertyDevices))) {
                try {
                    NSString* uid = name(id, kAudioDevicePropertyDeviceUID);
                    if (!get<UInt32>(id, at(kAudioDevicePropertyDeviceIsAlive)) || [uid hasPrefix:prefix]) continue;
                    const auto has = [&](AudioObjectPropertyScope scope) {
                        return !list<AudioObjectID>(id, at(kAudioDevicePropertyStreams, scope)).empty();
                    };
                    result.push_back({wide(uid), wide(name(id, kAudioObjectPropertyName)),
                        has(kAudioObjectPropertyScopeInput), has(kAudioObjectPropertyScopeOutput)});
                } catch (const Failure&) { /* The device disappeared during the scan. */ }
            }
            return result;
        }
    }
    std::vector<Program> programs() override {
        @autoreleasepool {
            std::vector<Program> result;
            for (const auto id : list<AudioObjectID>(kAudioObjectSystemObject, at(kAudioHardwarePropertyProcessObjectList))) {
                try {
                    if (!get<UInt32>(id, at(kAudioProcessPropertyIsRunningOutput))) continue;
                    const auto pid = get<pid_t>(id, at(kAudioProcessPropertyPID));
                    NSString* title = [NSRunningApplication runningApplicationWithProcessIdentifier:pid].localizedName;
                    if (!title.length) title = name(id, kAudioProcessPropertyBundleID);
                    result.push_back({static_cast<std::uint32_t>(pid), birth(pid), wide(title.length ? title : @"?")});
                } catch (const Failure&) { /* The program ended during the scan. */ }
            }
            return result;
        }
    }
    Access microphone(const std::shared_ptr<Waker>& waker) override {
        @autoreleasepool {
            // Without permission macOS delivers silence. The backend reports it instead.
            const auto status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
            if (status == AVAuthorizationStatusAuthorized) return Access::granted;
            // macOS ends a program that asks without a stated purpose.
            if (status != AVAuthorizationStatusNotDetermined ||
                ![NSBundle.mainBundle objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"]) return Access::denied;
            static std::atomic<bool> asked{false};
            if (!asked.exchange(true)) {
                const auto target = waker;
                [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL) {
                    asked = false;
                    target->signal();
                }];
            }
            return Access::asking;
        }
    }
    std::unique_ptr<Port> open(const Device& device, std::shared_ptr<Line> line) override {
        return std::make_unique<SystemPort>(device, std::move(line));
    }
};
} // namespace

Hal& systemHal() {
    static SystemHal hal;
    return hal;
}
std::unique_ptr<Backend> createCoreAudio() { return createCoreAudio(systemHal()); }
} // namespace fw
