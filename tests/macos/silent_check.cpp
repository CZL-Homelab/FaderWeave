// SPDX-License-Identifier: AGPL-3.0-only
// Optional, manual macOS check with real devices. Only a new child process is
// recorded. It plays silence to the default output, and so does the mixer. No
// microphone, no other program, no changed setting and no recording file.
#include "audio/coreaudio.hpp"
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstring>
#include <iostream>

extern char** environ;
namespace {
using namespace fw;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

Device output() {
    const AudioObjectPropertyAddress device{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    const AudioObjectPropertyAddress uid{kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectID id = kAudioObjectUnknown;
    UInt32 size = sizeof(id);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &device, 0, nullptr, &size, &id) || !id) throw Fault::device;
    CFStringRef text = nullptr;
    size = sizeof(text);
    if (AudioObjectGetPropertyData(id, &uid, 0, nullptr, &size, &text)) throw Fault::device;
    std::array<wchar_t, 512> name{};
    CFIndex used = 0;
    CFStringGetBytes(text, {0, CFStringGetLength(text)}, kCFStringEncodingUTF32LE, 0, false,
        reinterpret_cast<UInt8*>(name.data()), sizeof(name) - sizeof(wchar_t), &used);
    CFRelease(text);
    return {Kind::output, L"", L"", name.data()};
}

int silence() {
    auto line = std::make_shared<Line>(std::make_shared<Waker>());
    const auto port = systemHal().open(output(), line);
    line->prepare(port->layout()); // Nothing is queued, so it plays zeros.
    port->start();
    std::this_thread::sleep_for(8s);
    return 0;
}

int examine() {
    std::array<char, 4096> path{};
    std::uint32_t size = path.size();
    if (_NSGetExecutablePath(path.data(), &size)) return 2;
    char mode[] = "--only-zero-source";
    char* args[]{path.data(), mode, nullptr};
    pid_t child = 0;
    if (posix_spawn(&child, path.data(), nullptr, nullptr, args, environ)) return 3;
    Patch patch;
    patch.outputs[0] = output();
    for (const auto end = Clock::now() + 4s; Clock::now() < end && patch.inputs[0].kind == Kind::empty; std::this_thread::sleep_for(50ms))
        for (const auto& program : systemHal().programs())
            if (program.pid == static_cast<std::uint32_t>(child))
                patch.inputs[0] = {Kind::app, L"", L"", {}, program.pid, program.birth};
    int status = patch.inputs[0].kind == Kind::empty ? 5 : 0;
    Matrix settings; // The send stays at zero.
    settings.inputs = settings.outputs = 1;
    Session session(createCoreAudio);
    Status report;
    float peak = 0;
    unsigned resyncs = 0;
    if (!status) {
        session.start(patch, settings, false);
        for (const auto end = Clock::now() + 5s; Clock::now() < end; std::this_thread::sleep_for(15ms)) {
            report = session.poll();
            const auto in = report.meters.inputs[0], out = report.meters.outputs[0];
            peak = std::max({peak, in.l, in.r});
            resyncs += report.meters.resyncs;
            if (report.phase == Phase::failed) status = 6;
            else if (out.l != 0 || out.r != 0) status = 7;
            else if (peak > 2.f / 32768) status = 15;
            if (status || (report.captured >= 2 * rate && report.rendered >= 2 * rate)) break;
        }
        if (!status && (report.captured < 2 * rate || report.rendered < 2 * rate)) status = 8;
        session.stop();
        for (int i = 0; i < 400; ++i) {
            const auto phase = session.poll().phase;
            if (phase == Phase::stopped || phase == Phase::failed) break;
            std::this_thread::sleep_for(5ms);
        }
    }
    kill(child, SIGTERM);
    waitpid(child, nullptr, 0);
    std::cout << "Child-only capture frames " << report.captured << ", zero render frames " << report.rendered << ", buffer "
              << report.buffer << ", input peak " << peak << ", resyncs " << resyncs << ", fault " << static_cast<int>(report.fault)
              << ", slot " << report.slot << ", output " << report.output << ", detail " << static_cast<std::int32_t>(report.detail)
              << ", status " << status << '\n';
    return status;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    try {
        if (!std::strcmp(argv[1], "--only-zero-source")) return silence();
        if (!std::strcmp(argv[1], "--check-silent-process")) return examine();
    } catch (Fault fault) { std::cerr << "Fault " << static_cast<int>(fault) << '\n'; return 12; }
      catch (const Failure& failure) { std::cerr << "Fault " << static_cast<int>(failure.fault) << ", detail " << static_cast<std::int32_t>(failure.detail) << '\n'; return 12; }
    return 1;
}
