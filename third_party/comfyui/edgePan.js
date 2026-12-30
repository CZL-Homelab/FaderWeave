// SPDX-License-Identifier: GPL-3.0-only
// ComfyUI_frontend contributors, f139c90ddbb00255dc312dc386aeea0af560311e
// src/renderer/core/canvas/useAutoPan.ts
// 2026-12-30 FaderWeave contributors extracted edge velocity and timing
// constants with Node 24. Studio owns frame scheduling and cancellation.
// See THIRD_PARTY_NOTICES.md and LICENSES/GPL-3.0-only.txt.

const EDGE_THRESHOLD = 50;
const STALL_LIMIT_MS = 50;
const REFERENCE_FRAME_MS = 1000 / 60;
export function calculateEdgePanSpeed(pointerPos, minBound, maxBound, scale, maxPanSpeed) {
    if (maxPanSpeed <= 0) return 0;
    const distFromMin = pointerPos - minBound;
    const distFromMax = maxBound - pointerPos;
    if (distFromMin < 0) return -maxPanSpeed / scale;
    if (distFromMax < 0) return maxPanSpeed / scale;
    if (distFromMin < EDGE_THRESHOLD) {
        return -maxPanSpeed * (1 - distFromMin / EDGE_THRESHOLD) / scale;
    }
    if (distFromMax < EDGE_THRESHOLD) {
        return maxPanSpeed * (1 - distFromMax / EDGE_THRESHOLD) / scale;
    }
    return 0;
}
export { STALL_LIMIT_MS, REFERENCE_FRAME_MS };
