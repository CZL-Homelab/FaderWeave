// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/session.hpp"

namespace fw {
// Both honor the standard PipeWire environment, so tests can select a private,
// synthetic server. Neither call creates a stream on its own.
Catalog scanPipeWire();
std::unique_ptr<Backend> createPipeWire();
} // namespace fw
