// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string_view>

namespace fw {
// Only the local layout editor needs room for eight short display captions.
// Studio rechecks the parsed operation and binding before accepting anything.
constexpr bool panelRequest(std::wstring_view text) noexcept {
    return text.starts_with(L'{') && (text.size() <= 256 ||
        (text.size() <= 512 && text.starts_with(LR"({"panel":"save",)")));
}
} // namespace fw
