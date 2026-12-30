// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <string>

namespace fw::local_file {
// Do not follow junctions or symlinks on the way to a user-selected directory.
// Pin the local volume and check both handles against the resolved name. Cloud
// sync is a separate user setting, even on an ordinary local drive.
struct Directory {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~Directory() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};

inline bool matches(HANDLE handle, const std::wstring& expected, bool directory) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory) return false;
    std::wstring actual(expected.size() + 1, L'\0');
    const auto size = GetFinalPathNameByHandleW(handle, actual.data(), static_cast<DWORD>(actual.size()),
        FILE_NAME_NORMALIZED | VOLUME_NAME_GUID);
    return size == expected.size() &&
        CompareStringOrdinal(actual.c_str(), -1, expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}

inline bool localPath(const std::wstring& path, std::wstring& destination, Directory& parent) {
    if (path.size() < 8 || !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path[1] != L':' || path[2] != L'\\' || path.find_first_of(L":/", 2) != std::wstring::npos) return false;
    const wchar_t root[]{path[0], L':', L'\\', L'\0'};
    const auto drive = GetDriveTypeW(root);
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK) return false;
    wchar_t volume[64]{};
    if (!GetVolumeNameForVolumeMountPointW(root, volume, 64)) return false;
    std::wstring folder(volume);
    for (std::size_t first = 3; ; ) {
        const auto end = path.find(L'\\', first);
        const auto part = path.substr(first, end - first);
        if (part.empty() || part.back() == L'.' || part.back() == L' ') return false;
        if (end == std::wstring::npos) {
            destination = folder + part;
            break;
        }
        folder += part;
        const auto attributes = GetFileAttributesW(folder.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        folder += L'\\';
        first = end + 1;
    }
    if (folder != volume) folder.pop_back();
    parent.handle = CreateFileW(folder.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    return parent.handle != INVALID_HANDLE_VALUE && matches(parent.handle, folder, true);
}
} // namespace fw::local_file
