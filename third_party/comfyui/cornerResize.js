// SPDX-License-Identifier: GPL-3.0-only
// ComfyUI_frontend contributors, f139c90ddbb00255dc312dc386aeea0af560311e
// packages/graph-model/src/arrange/cornerResize.ts
// 2026-12-30 FaderWeave contributors converted TypeScript to JS with Node 24.
// See THIRD_PARTY_NOTICES.md and LICENSES/GPL-3.0-only.txt.

function snapTo(value, grid, rounding = 'round') {
    return grid * Math[rounding](value / grid);
}
export const GROUP_RESIZE_REACH = 10;
export function resizeCornerAt([left, top, width, height], x, y) {
    const right = left + width;
    const bottom = top + height;
    if (x < left || x > right || y < top || y > bottom) return;
    const depth = Math.min(GROUP_RESIZE_REACH, width / 4, height / 4);
    const west = x - left < depth;
    const east = right - x < depth;
    const north = y - top < depth;
    const south = bottom - y < depth;
    const nearX = west ? x - left : right - x;
    const nearY = north ? y - top : bottom - y;
    if (!(west || east) || !(north || south) || nearX + nearY > depth) return;
    if (north) return west ? 'NW' : 'NE';
    return west ? 'SW' : 'SE';
}
export function hasWestEdge(corner) {
    return corner === 'SW' || corner === 'NW';
}
export function hasNorthEdge(corner) {
    return corner === 'NE' || corner === 'NW';
}
export function resizeFromCorner(start, corner, deltaX, deltaY, grid = 0, sizeRounding = 'round') {
    const west = hasWestEdge(corner);
    const north = hasNorthEdge(corner);
    const x = west ? start.x + deltaX : start.x;
    const y = north ? start.y + deltaY : start.y;
    const width = start.width + (west ? -deltaX : deltaX);
    const height = start.height + (north ? -deltaY : deltaY);
    if (!grid) return {
        x,
        y,
        width,
        height
    };
    const edgeX = snapTo(x, grid);
    const edgeY = snapTo(y, grid);
    return {
        x: west ? edgeX : x,
        y: north ? edgeY : y,
        width: west ? start.x + start.width - edgeX : snapTo(width, grid, sizeRounding),
        height: north ? start.y + start.height - edgeY : snapTo(height, grid, sizeRounding)
    };
}
export function clampToMinimum(box, corner, minWidth, minHeight) {
    const width = Math.max(box.width, minWidth);
    const height = Math.max(box.height, minHeight);
    return {
        x: hasWestEdge(corner) ? box.x + box.width - width : box.x,
        y: hasNorthEdge(corner) ? box.y + box.height - height : box.y,
        width,
        height
    };
}
export function resizeBox(start, corner, delta, { grid = 0, sizeRounding, minAt, snap }) {
    const resized = resizeFromCorner(start, corner, delta.x, delta.y, grid, sizeRounding);
    const min = minAt(resized.width);
    const snapped = snap?.(resized, min) ?? resized;
    const { width, height } = snapped.width === resized.width ? min : minAt(snapped.width);
    return clampToMinimum(snapped, corner, width, height);
}
