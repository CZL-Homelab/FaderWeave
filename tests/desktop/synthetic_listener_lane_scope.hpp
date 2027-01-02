// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-only alias for the native audio control-side R&D adapter. It stays
// header-only, is never linked into a host or production bank, and does not
// represent a real listener or audio device.
#include "audio/listener_plan_scope.hpp"

namespace fw::synthetic_rnd {

using SyntheticListenerLaneScope = fw::listener_rnd::ListenerPlanScope;

} // namespace fw::synthetic_rnd
