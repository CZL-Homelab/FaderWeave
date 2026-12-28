// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/session.hpp"
#include "hal.hpp"

namespace fw {
// Lists devices without opening any.
Catalog scanCoreAudio(Hal& hal = systemHal());

// The host asks for microphone access before a run. A run without it fails.
// macOS cannot report a refusal to record other programs. They stay silent.
std::unique_ptr<Backend> createCoreAudio(Hal& hal);
std::unique_ptr<Backend> createCoreAudio();
} // namespace fw
