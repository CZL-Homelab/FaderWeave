// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <algorithm>

namespace fw::desktop {

// Positive physical insets. The host and the geometry fixture supply the
// same contract without consulting a display during the offline tests.
using PadInsets = bool (*)(UINT, RECT&) noexcept;

// Both rectangles are physical. Bounds include the native frame.
struct PadPlacement {
    RECT bounds{}, work{};
    UINT dpi{};

    // After unplug, a clamped frame at the old DPI can be temporary. If
    // the DPI stays the same, a user move, size switch or close saves it.
    bool canSaveRescue(UINT observed) const noexcept {
        return observed && observed != dpi;
    }

    // Resizing on an available monitor preserves fractional travel. If the
    // saved monitor is gone, carry the logical inset to the surviving work
    // area. In both cases keep an edge-aligned pad against that edge.
    RECT fit(RECT area, UINT scale, SIZE preferred = {}, bool detached = false,
             PadInsets insets = nullptr) const noexcept {
        RECT from{}, to{};
        // A caption and each resize border round independently. If either
        // measurement fails, keep both sides in outer-frame coordinates.
        if (scale != dpi && insets && (!insets(dpi,from) || !insets(scale,to))) from = to = {};
        const auto extent = [&](LONG length, LONG prior, LONG next) -> LONG {
            if (length <= prior) return std::max<LONG>(1,MulDiv(length,scale,dpi));
            return std::max<LONG>(1,MulDiv(length-prior,scale,dpi))+next;
        };
        const auto offset = [&](LONG before, LONG after, LONG room, LONG prior, LONG next) -> LONG {
            if (before <= 0) return 0;
            if (after <= 0) return room;
            if (detached) return std::clamp<LONG>(MulDiv(before+prior,scale,dpi)-next,0,room);
            return MulDiv(before,room,before+after);
        };
        const auto width = area.right-area.left, height = area.bottom-area.top;
        const LONG w = std::min(width,preferred.cx ? preferred.cx :
            extent(bounds.right-bounds.left,from.left+from.right,to.left+to.right));
        const LONG h = std::min(height,preferred.cy ? preferred.cy :
            extent(bounds.bottom-bounds.top,from.top+from.bottom,to.top+to.bottom));
        const auto x = area.left + offset(bounds.left-work.left,work.right-bounds.right,width-w,from.left,to.left);
        const auto y = area.top + offset(bounds.top-work.top,work.bottom-bounds.bottom,height-h,from.top,to.top);
        return {x,y,x+w,y+h};
    }
};

// One pair per Pad. A closed compact window reopens at its normal bounds.
struct PadPositions {
    PadPlacement normal{}, compact{};
    PadPlacement& at(bool isCompact) noexcept { return isCompact ? compact : normal; }

    RECT rescue(bool isCompact, const PadPlacement& current, bool detached, PadInsets insets) const noexcept {
        const auto& saved = isCompact ? compact : normal;
        if (detached && saved.dpi) return saved.fit(current.work,current.dpi,{},true,insets);
        return current.fit(current.work,current.dpi);
    }
};

} // namespace fw::desktop
