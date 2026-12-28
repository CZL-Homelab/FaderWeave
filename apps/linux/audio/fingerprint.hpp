// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string>
#include <string_view>

namespace fw {
// SHA-256 in lowercase hexadecimal. Correlates a selection across launches
// without storing device names, which can contain hardware serial numbers.
std::wstring fingerprint(std::string_view text);
} // namespace fw
