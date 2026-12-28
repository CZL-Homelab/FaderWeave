// SPDX-License-Identifier: AGPL-3.0-only
// Optional, manual Windows 11 check. Only a new child is captured. Both clients
// write silence to the multimedia playback endpoint. No endpoint loopback,
// session enumeration, default-device change, microphone or recording file.
#include "audio/devices.hpp"
#include <audioclient.h>
#include <iostream>
#include <memory>

namespace {
using namespace fw;
ComPtr<IMMDevice> output() {
    auto api = enumerator();
    ComPtr<IMMDevice> device;
    require(api->GetDefaultAudioEndpoint(eRender, eMultimedia, &device));
    return device;
}

int silence() {
    auto device = output();
    ComPtr<IAudioClient> client;
    require(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, &client));
    WAVEFORMATEX* format{};
    require(client->GetMixFormat(&format));
    std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> cleanup(format, CoTaskMemFree);
    require(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_NOPERSIST, 400000, 0, format, nullptr));
    ComPtr<IAudioRenderClient> render;
    require(client->GetService(IID_PPV_ARGS(&render)));
    UINT32 size = 0;
    require(client->GetBufferSize(&size));
    const auto fill = [&](UINT32 count) {
        if (!count) return;
        BYTE* bytes{};
        require(render->GetBuffer(count, &bytes));
        ZeroMemory(bytes, static_cast<size_t>(count) * format->nBlockAlign);
        require(render->ReleaseBuffer(count, AUDCLNT_BUFFERFLAGS_SILENT));
    };
    fill(size);
    require(client->Start());
    const auto end = GetTickCount64() + 3500;
    while (GetTickCount64() < end) {
        Sleep(8);
        UINT32 padding = 0;
        require(client->GetCurrentPadding(&padding));
        if (padding < size) fill(size - padding);
    }
    require(client->Stop());
    return 0;
}

int check() {
    auto device = output();
    LPWSTR id{};
    require(device->GetId(&id));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> cleanup(id, CoTaskMemFree);
    Patch patch;
    patch.outputs[0] = {Kind::output, L"", L"", id};
    wchar_t executable[32768]{};
    const auto length = GetModuleFileNameW(nullptr, executable, 32768);
    if (length == 0 || length >= 32768) return 2;
    std::wstring args = L"\"" + std::wstring(executable) + L"\" --only-zero-source";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(executable, args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
        nullptr, nullptr, &si, &pi)) return 3;
    Handle child(pi.hProcess), thread(pi.hThread);
    FILETIME start{}, end{}, kernel{}, user{};
    if (!GetProcessTimes(child.get(), &start, &end, &kernel, &user)) return 4;
    patch.inputs[0] = {Kind::app, L"", L"", {}, pi.dwProcessId,
        (static_cast<std::uint64_t>(start.dwHighDateTime) << 32) | start.dwLowDateTime};
    if (WaitForSingleObject(child.get(), 500) != WAIT_TIMEOUT) return 5;
    Matrix settings;
    settings.inputs = settings.outputs = 1;
    // Leave the send multiplier at zero even if the child unexpectedly misbehaves.
    Session session(createWasapi);
    session.start(patch, settings, false);
    const auto deadline = GetTickCount64() + 2200;
    Status report;
    int status = 0;
    float inputPeak = 0;
    while (GetTickCount64() < deadline) {
        Sleep(15);
        report = session.poll();
        if (report.phase == Phase::failed) {
            std::cerr << "Stream error " << static_cast<int>(report.fault) << ", HRESULT "
                      << std::hex << static_cast<unsigned>(report.detail) << '\n';
            status = 6;
            break;
        }
        const auto in = report.meters.inputs[0], out = report.meters.outputs[0];
        // The render path must be exactly silent. Report the independent process
        // tap's residual instead of assuming bit-perfect round trips through
        // Windows. Abort on anything larger than two units of signed PCM16.
        inputPeak = std::max({inputPeak, in.l, in.r});
        if (out.l != 0 || out.r != 0) status = 7;
        else if (inputPeak > 2.f/32768) status = 15;
        if (status || (report.rendered >= rate && report.captured >= rate)) break;
    }
    session.stop();
    if (status == 0 && (report.rendered < rate || report.captured < rate)) status = 8;
    for (int i = 0; i < 200; ++i) {
        const auto phase = session.poll().phase;
        if (phase == Phase::stopped || phase == Phase::failed) break;
        Sleep(5);
    }
    std::cout << "Child-only capture frames " << report.captured << ", zero render frames " << report.rendered
              << ", buffer " << report.buffer << ", status " << status
              << ", input absolute peak " << inputPeak << ", output strictly zero " << (status != 7) << '\n';
    if (WaitForSingleObject(child.get(), 5000) != WAIT_OBJECT_0) return 9;
    DWORD childCode{};
    if (!GetExitCodeProcess(child.get(), &childCode) || childCode) return 10;
    return status;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 1;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 11;
    int status = 1;
    try {
        const std::wstring_view argument(argv[1]);
        if (argument == L"--only-zero-source") status = silence();
        if (argument == L"--check-silent-process") status = check();
    } catch (HRESULT hr) {
        std::cerr << "Audio setup HRESULT " << std::hex << static_cast<unsigned>(hr) << '\n';
        status = 12;
    } catch (...) { status = 13; }
    CoUninitialize();
    return status;
}
