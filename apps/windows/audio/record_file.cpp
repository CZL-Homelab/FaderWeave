// SPDX-License-Identifier: AGPL-3.0-only
#include "record_file.hpp"
#include "local_path.hpp"
#include <shobjidl.h>
#include <wrl/client.h>
#include <cwchar>
#include <string>

namespace fw {
// MSVC includes a path-dependent discriminator in anonymous-namespace RTTI.
// Keep the private writer's type name stable across independent checkouts.
namespace record_detail {
struct ShellPath {
    PWSTR value = nullptr;
    ~ShellPath() { CoTaskMemFree(value); }
};

using local_file::Directory;
using local_file::matches;

class WaveFile final : public RecordSink {
    std::wstring path;
    HANDLE handle = INVALID_HANDLE_VALUE;
    bool seek(unsigned offset) noexcept {
        LARGE_INTEGER at{};
        at.QuadPart = offset;
        return SetFilePointerEx(handle, at, nullptr, FILE_BEGIN) != FALSE;
    }
public:
    explicit WaveFile(std::wstring name) : path(std::move(name)) {}
    ~WaveFile() override {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
    Cancel canceller() const noexcept override {
        return [](std::thread::native_handle_type writer) noexcept { CancelSynchronousIo(writer); };
    }
    RecordError open() noexcept override try {
        Directory parent;
        std::wstring destination;
        if (path.size()<8 || _wcsicmp(path.c_str()+path.size()-4,L".wav")!=0 ||
            !local_file::localPath(path, destination, parent) || interrupted()) return RecordError::destination;
        handle = CreateFileW(destination.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0, nullptr, CREATE_NEW,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const auto code = GetLastError();
            return code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS ?
                RecordError::exists : RecordError::destination;
        }
        if (!matches(handle, destination, false)) return RecordError::destination;
        return RecordError::none;
    } catch (...) {
        return RecordError::destination;
    }
    bool append(std::span<const std::uint8_t> bytes) noexcept override {
        DWORD sent = 0;
        return WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &sent, nullptr)
            && sent == bytes.size();
    }
    bool seal(std::span<const std::uint8_t> header, unsigned fileBytes) noexcept override {
        // Recover as much as possible after a short write. Try the header even
        // if trimming failed. Surface failure of every finalization step.
        const bool trimmed = !interrupted() && seek(fileBytes) && !interrupted() && SetEndOfFile(handle);
        const bool patched = !interrupted() && seek(0) && !interrupted() && append(header);
        const bool flushed = !interrupted() && FlushFileBuffers(handle) != FALSE;
        const bool closed = CloseHandle(handle) != FALSE;
        handle = INVALID_HANDLE_VALUE;
        return trimmed && patched && flushed && closed;
    }
};
} // namespace record_detail

RecordChoice reviewRecording(HWND owner, unsigned slot, bool probe, bool zh) noexcept {
    if (!owner || !IsWindowVisible(owner) || IsIconic(owner) || GetForegroundWindow() != owner || slot >= maxOutputs)
        return {nullptr, RecordError::unavailable};
    try {
        Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
        auto check = [](HRESULT hr) { if (FAILED(hr)) throw hr; };
        check(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)));
        FILEOPENDIALOGOPTIONS flags{};
        check(dialog->GetOptions(&flags));
        flags |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_STRICTFILETYPES | FOS_DONTADDTORECENT |
            FOS_NOCHANGEDIR | FOS_NOTESTFILECREATE | FOS_NODEREFERENCELINKS;
        flags &= ~(FOS_OVERWRITEPROMPT | FOS_CREATEPROMPT);
        check(dialog->SetOptions(flags));
        const COMDLG_FILTERSPEC type{L"WAV · PCM 24-bit · 48 kHz · Stereo", L"*.wav"};
        check(dialog->SetFileTypes(1, &type));
        check(dialog->SetDefaultExtension(L"wav"));
        const std::wstring prefix = zh ? (probe ? L"录制试运行合成信号 · 输出 " : L"录制本机混音 · 输出 ") :
            (probe ? L"Record synthetic test · Output " : L"Record live mix · Output ");
        check(dialog->SetTitle((prefix + std::to_wstring(slot + 1) +
            (zh ? L" · 仅新文件" : L" · New file only")).c_str()));
        check(dialog->SetOkButtonLabel(zh ? L"开始录音" : L"Start recording"));
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t name[64]{};
        swprintf_s(name, L"FaderWeave-%04d%02d%02d-%02d%02d%02d.wav", now.wYear, now.wMonth, now.wDay,
            now.wHour, now.wMinute, now.wSecond);
        check(dialog->SetFileName(name));
        const auto result = dialog->Show(owner);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
        check(result);
        Microsoft::WRL::ComPtr<IShellItem> item;
        check(dialog->GetResult(&item));
        record_detail::ShellPath path;
        check(item->GetDisplayName(SIGDN_FILESYSPATH, &path.value));
        if (!path.value) return {nullptr, RecordError::destination};
        return {std::make_unique<record_detail::WaveFile>(path.value), RecordError::none};
    } catch (...) {
        return {nullptr, RecordError::unavailable};
    }
}
} // namespace fw
