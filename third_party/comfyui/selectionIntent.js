// SPDX-License-Identifier: GPL-3.0-only
// ComfyUI_frontend contributors, f139c90ddbb00255dc312dc386aeea0af560311e
// src/core/selection/selectionIntent.ts
// 2026-12-31 FaderWeave contributors converted TypeScript to JS with Node 24.
// See THIRD_PARTY_NOTICES.md and LICENSES/GPL-3.0-only.txt.

function hasToggleModifier(modifiers) {
    return Boolean(modifiers?.shiftKey || modifiers?.ctrlKey || modifiers?.metaKey);
}
export function resolveClickSelection({ hasItem, isSelected, modifiers, multiSelect, selectOnly, sticky }) {
    const toggling = hasToggleModifier(modifiers);
    if (!hasItem) {
        if (selectOnly) return 'none';
        return !toggling || multiSelect ? 'clear' : 'none';
    }
    const modifying = toggling || multiSelect || selectOnly;
    if (!isSelected) return modifying ? 'add' : 'replace';
    if (sticky) return 'none';
    return modifying ? 'remove' : 'replace';
}
export function resolveMarqueeSelection(modifiers) {
    if (modifiers.shiftKey) return 'add';
    if (modifiers.altKey) return 'subtract';
    return 'replace';
}
export function applyMarqueeSelection(intent, current, enclosed) {
    switch(intent){
        case 'add':
            return new Set([
                ...current,
                ...enclosed
            ]);
        case 'subtract':
            return new Set([
                ...current
            ].filter((item)=>!enclosed.has(item)));
        case 'replace':
            return new Set(enclosed);
    }
}
