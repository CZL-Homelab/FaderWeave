// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string_view>

namespace fw {

// Studio owns the subscription. The pad never sends these commands itself.
// Keep the foreground and any faster host deadlines (e.g. a mute handshake).
class PanelMeters {
    bool requested = true;
public:
    constexpr void reset() noexcept { requested = true; }
    constexpr bool receive(std::wstring_view command, bool visible, bool second = false) noexcept {
        const auto on = second ? L"deck2-watch:on" : L"deck-watch:on";
        const auto off = second ? L"deck2-watch:off" : L"deck-watch:off";
        if (command != on && command != off) return false;
        requested = !visible || command == on;
        return true;
    }
    constexpr bool watching(bool visible, bool companion = false) const noexcept {
        return (visible && requested) || companion;
    }
    constexpr unsigned interval(unsigned host, bool visible, bool companion = false) const noexcept {
        return host == 250 && watching(visible, companion) ? 125 : host;
    }
};
} // namespace fw
