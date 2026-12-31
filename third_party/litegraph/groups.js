// SPDX-License-Identifier: MIT
/*
Copyright (C) 2013 by Javi Agenjo

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
*/
// ComfyUI_frontend f139c90, src/lib/litegraph/src/{measure,LGraphGroup}.ts.
// Adapted 2026-12-30 for FaderWeave. Take rectangular snapshots from the DOM,
// and enumerate the flat canvas once. Contained groups are visual frames.
export function isPointInRect(point, rect) {
    return point[0] >= rect[0] && point[0] < rect[0] + rect[2] && point[1] >= rect[1] && point[1] < rect[1] + rect[3];
}
export function isInRect(x, y, rect) {
    return x >= rect[0] && x < rect[0] + rect[2] && y >= rect[1] && y < rect[1] + rect[3];
}
export function overlapBounding(a, b) {
    const aRight = a[0] + a[2];
    const aBottom = a[1] + a[3];
    const bRight = b[0] + b[2];
    const bBottom = b[1] + b[3];
    return a[0] > bRight || a[1] > bBottom || aRight < b[0] || aBottom < b[1] ? false : true;
}
export function containsCenter(a, b) {
    const centerX = b[0] + b[2] * 0.5;
    const centerY = b[1] + b[3] * 0.5;
    return isInRect(centerX, centerY, a);
}
export function containsRect(a, b) {
    const aRight = a[0] + a[2];
    const aBottom = a[1] + a[3];
    const bRight = b[0] + b[2];
    const bBottom = b[1] + b[3];
    const identical = a[0] === b[0] && a[1] === b[1] && aRight === bRight && aBottom === bBottom;
    return !identical && a[0] <= b[0] && a[1] <= b[1] && aRight >= bRight && aBottom >= bBottom;
}
export function recomputeInsideNodes(bounds, nodes, reroutes, groups) {
    const children = new Set();
    for (const node of nodes){
        if (containsCenter(bounds, node.boundingRect)) {
            children.add(node);
        }
    }
    for (const reroute of reroutes.values()){
        if (isPointInRect(reroute.pos, bounds)) children.add(reroute);
    }
    for (const group of groups){
        if (containsRect(bounds, group.boundingRect)) {
            children.add(group);
        }
    }
    return children;
}

// 2026-12-31: LGraphGroup.recomputeInsideNodes orders parents before their
// descendants. Insert each frame before its first child, retaining the order
// of peers even when the original list was interleaved. Strict enclosure is
// transitive, so any existing parent already precedes that child. No graph
// mutation, recursion or ambiguous non-transitive sort comparator.
export function orderGroups(groups) {
    const ordered = [];
    for (const group of groups) {
        const index = ordered.findIndex(child => containsRect(group.boundingRect, child.boundingRect));
        if (index < 0) ordered.push(group);
        else ordered.splice(index, 0, group);
    }
    return ordered;
}

// ComfyUI_frontend f139c90, src/lib/litegraph/src/utils/collections.ts.
// Adapted 2026-12-31: iterative walk of the frozen, bounded drag snapshot.
export function getAllNestedItems(items) {
    const allItems = new Set();
    for (const item of items) if (!item.pinned) allItems.add(item);
    // Set iteration visits additions once, including shared descendants.
    for (const item of allItems) {
        if (!item.children) continue;
        for (const child of item.children) if (!child.pinned) allItems.add(child);
    }
    return allItems;
}
