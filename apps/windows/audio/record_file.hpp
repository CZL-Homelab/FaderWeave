// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "studio_bridge.hpp"
#include <windows.h>

namespace fw {

// Run on the foreground STA outside WebView callbacks. Revalidate the run and
// output after the modal dialog returns. Never pass a file path across the bridge.
RecordChoice reviewRecording(HWND owner, unsigned slot, bool probe, bool zh) noexcept;
} // namespace fw
