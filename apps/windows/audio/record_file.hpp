// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/recorder.hpp"
#include <windows.h>

namespace fw {

struct RecordChoice {
    std::unique_ptr<RecordSink> sink;
    RecordError error = RecordError::none; // No sink and no error means user cancellation.
};

// Run on the foreground STA outside WebView callbacks. Revalidate the run and
// output after the modal dialog returns. Never pass a file path across the bridge.
RecordChoice reviewRecording(HWND owner, unsigned slot, bool probe, bool zh) noexcept;
} // namespace fw
