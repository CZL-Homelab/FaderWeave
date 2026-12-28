// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/session.hpp"
#include "hal.hpp"

namespace fw {
// Lists devices without opening any.
Catalog scanCoreAudio(Hal& hal = systemHal());

// The first run with a microphone asks for access and can be stopped meanwhile.
// macOS cannot report a refusal to record other programs. They stay silent.
std::unique_ptr<Backend> createCoreAudio(Hal& hal);
std::unique_ptr<Backend> createCoreAudio();
} // namespace fw
