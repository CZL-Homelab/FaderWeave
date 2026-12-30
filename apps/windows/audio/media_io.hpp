// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "media.hpp"

namespace fw::media {
// Check actual bytes even when the server did not declare a length.
struct DownloadBudget {
    static constexpr DWORD limit=32*1024*1024;
    DWORD declared=0, total=0;
    bool accept(DWORD bytes) noexcept {
        if (bytes>limit-total || (declared && total+bytes>declared)) return false;
        total+=bytes;
        return true;
    }
    bool complete() const noexcept { return total && (!declared || total==declared); }
};
ComPtr<IStream> download(std::wstring_view url, const std::atomic<MediaState>& state);
ComPtr<IStream> local(const std::wstring& path);
} // namespace fw::media
