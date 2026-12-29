// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <algorithm>

namespace fw::desktop {

// Keep a window's size in logical pixels and its position as a fraction
// of the available travel. A right-aligned pad stays against the right edge.
struct PadPlacement {
    RECT bounds{}, work{};
    UINT dpi{};

    RECT fit(RECT area, UINT scale, SIZE preferred = {}) const noexcept {
        const auto offset = [](LONG before, LONG after, LONG room) {
            if (before <= 0) return 0;
            if (after <= 0) return static_cast<int>(room);
            return MulDiv(before,room,before+after);
        };
        const auto width = area.right-area.left, height = area.bottom-area.top;
        const LONG w = std::min<LONG>(width,preferred.cx ? preferred.cx : MulDiv(bounds.right-bounds.left,scale,dpi));
        const LONG h = std::min<LONG>(height,preferred.cy ? preferred.cy : MulDiv(bounds.bottom-bounds.top,scale,dpi));
        const auto x = area.left + offset(bounds.left-work.left,work.right-bounds.right,width-w);
        const auto y = area.top + offset(bounds.top-work.top,work.bottom-bounds.bottom,height-h);
        return {x,y,x+w,y+h};
    }
};

} // namespace fw::desktop
