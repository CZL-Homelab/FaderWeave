// SPDX-License-Identifier: GPL-3.0-only
// ComfyUI_frontend contributors, f139c90ddbb00255dc312dc386aeea0af560311e
// src/renderer/extensions/minimap/composables/{useMinimapInteraction,useMinimapViewport}.ts
// 2026-12-31 FaderWeave contributors extracted wheel scaling and centerViewOn.
// Studio passes CSS viewport dimensions and the active DragAndScale instance.
// See THIRD_PARTY_NOTICES.md and LICENSES/GPL-3.0-only.txt.

export function minimapScale(ds, deltaY) {
    const delta = deltaY > 0 ? 0.9 : 1.1;
    const newScale = ds.scale * delta;
    if (newScale < ds.min_scale || newScale > ds.max_scale) return;
    return newScale;
}

export function centerViewOn(ds, worldX, worldY, canvasDimensions) {
    const viewportWidth = canvasDimensions.width / ds.scale;
    const viewportHeight = canvasDimensions.height / ds.scale;
    ds.offset[0] = -(worldX - viewportWidth / 2);
    ds.offset[1] = -(worldY - viewportHeight / 2);
}
