// SPDX-License-Identifier: GPL-3.0-only
// ComfyUI_frontend contributors, f139c90ddbb00255dc312dc386aeea0af560311e
// packages/graph-model/src/arrange/snapSolver.ts
// 2026-12-30 FaderWeave contributors converted TS with Node 24 and added .js to imports.
// See THIRD_PARTY_NOTICES.md and LICENSES/GPL-3.0-only.txt.

import { ALIGNED_EPSILON } from './arrange.js';
import { hasNorthEdge, hasWestEdge } from './cornerResize.js';
const KIND_PRIORITY = {
    wire: 3,
    spacing: 2,
    edge: 1,
    size: 1
};
const SPACING_NEIGHBOR_SCAN = 64;
const LINE_BUCKET_SIZE = 64;
function right(b) {
    return b.x + b.width;
}
function bottom(b) {
    return b.y + b.height;
}
function bodyTop(b) {
    return b.y + b.titleHeight;
}
function anchorValue(box, anchor) {
    switch(anchor){
        case 'left':
            return box.x;
        case 'center':
            return box.x + box.width / 2;
        case 'right':
            return right(box);
        case 'top':
            return box.y;
        case 'body':
            return bodyTop(box);
        case 'middle':
            return box.y + box.height / 2;
        case 'bottom':
            return bottom(box);
    }
}
function crossRange(box, axis) {
    return axis === 'x' ? [
        box.y,
        bottom(box)
    ] : [
        box.x,
        right(box)
    ];
}
function overlapsAcross(a, b, axis) {
    return axis === 'x' ? a.y < bottom(b) && b.y < bottom(a) : a.x < right(b) && b.x < right(a);
}
function crossDistance(a, b, axis) {
    const [a0, a1] = crossRange(a, axis);
    const [b0, b1] = crossRange(b, axis);
    return Math.max(0, a0 - b1, b0 - a1);
}
function spanLine(axis, at, a, b) {
    const [a0, a1] = crossRange(a, axis);
    const [b0, b1] = crossRange(b, axis);
    return {
        kind: 'line',
        axis,
        at: Math.round(at * 2) / 2,
        from: Math.min(a0, b0),
        to: Math.max(a1, b1)
    };
}
function gapGuide(axis, first, second) {
    const [a0, a1] = crossRange(first, axis);
    const [b0, b1] = crossRange(second, axis);
    const from = axis === 'x' ? right(first) : bottom(first);
    const to = axis === 'x' ? second.x : second.y;
    return {
        kind: 'gap',
        axis,
        from,
        to,
        cross: (Math.max(a0, b0) + Math.min(a1, b1)) / 2
    };
}
function orderedAlong(a, b, axis) {
    return (axis === 'x' ? a.x <= b.x : a.y <= b.y) ? [
        a,
        b
    ] : [
        b,
        a
    ];
}
function addEdgeLines(add, target, gap) {
    function align(axis, anchor, value) {
        add({
            axis,
            anchor,
            value,
            kind: 'edge',
            alignedWith: target,
            guides: (box)=>[
                    spanLine(axis, value, box, target)
                ]
        });
    }
    function abut(axis, anchor, value) {
        add({
            axis,
            anchor,
            value,
            kind: 'edge',
            isValid: (box)=>overlapsAcross(box, target, axis),
            guides: (box)=>[
                    gap === 0 ? spanLine(axis, value, box, target) : gapGuide(axis, ...orderedAlong(box, target, axis))
                ]
        });
    }
    align('x', 'left', target.x);
    align('x', 'right', right(target));
    align('x', 'center', target.x + target.width / 2);
    abut('x', 'left', right(target) + gap);
    abut('x', 'right', target.x - gap);
    align('y', 'body', bodyTop(target));
    align('y', 'bottom', bottom(target));
    align('y', 'middle', target.y + target.height / 2);
    abut('y', 'top', bottom(target) + gap);
    abut('y', 'bottom', target.y - gap);
}
function addSpacingLinesFor(add, first, second, axis) {
    const start = axis === 'x' ? 'left' : 'top';
    const end = axis === 'x' ? 'right' : 'bottom';
    const center = axis === 'x' ? 'center' : 'middle';
    const firstEnd = anchorValue(first, end);
    const secondStart = anchorValue(second, start);
    const room = secondStart - firstEnd;
    if (room <= 0) return;
    function overlapsBoth(box) {
        return overlapsAcross(box, first, axis) && overlapsAcross(box, second, axis);
    }
    function size(box) {
        return axis === 'x' ? box.width : box.height;
    }
    add({
        axis,
        anchor: center,
        value: (firstEnd + secondStart) / 2,
        kind: 'spacing',
        isValid: (box)=>size(box) < room && overlapsBoth(box),
        guides: (box)=>[
                gapGuide(axis, first, box),
                gapGuide(axis, box, second)
            ]
    });
    add({
        axis,
        anchor: start,
        value: anchorValue(second, end) + room,
        kind: 'spacing',
        isValid: (box)=>overlapsAcross(box, second, axis),
        guides: (box)=>[
                gapGuide(axis, first, second),
                gapGuide(axis, second, box)
            ]
    });
    add({
        axis,
        anchor: end,
        value: anchorValue(first, start) - room,
        kind: 'spacing',
        isValid: (box)=>overlapsAcross(box, first, axis),
        guides: (box)=>[
                gapGuide(axis, box, first),
                gapGuide(axis, first, second)
            ]
    });
}
function nextAlong(sorted, i, axis) {
    const first = sorted[i];
    const firstEnd = anchorValue(first, axis === 'x' ? 'right' : 'bottom');
    const last = Math.min(sorted.length, i + 1 + SPACING_NEIGHBOR_SCAN);
    for(let j = i + 1; j < last; j++){
        const box = sorted[j];
        if (overlapsAcross(first, box, axis) && anchorValue(box, axis === 'x' ? 'left' : 'top') >= firstEnd) return box;
    }
}
function addSpacingLines(add, targets, axis) {
    const sorted = [
        ...targets
    ].sort((a, b)=>a[axis] - b[axis]);
    for (const [i, first] of sorted.entries()){
        const next = nextAlong(sorted, i, axis);
        if (next) addSpacingLinesFor(add, first, next, axis);
    }
}
function sizeGuide(axis, box) {
    return axis === 'x' ? {
        kind: 'size',
        axis,
        from: box.x,
        to: right(box),
        cross: box.y
    } : {
        kind: 'size',
        axis,
        from: box.y,
        to: bottom(box),
        cross: box.x
    };
}
function sizeLines(start, edges, target) {
    function matching(axis, anchor, value) {
        return {
            axis,
            anchor,
            value,
            kind: 'size',
            sizedLike: target,
            guides: (box)=>[
                    sizeGuide(axis, box),
                    sizeGuide(axis, target)
                ]
        };
    }
    return [
        edges.x === 'left' && matching('x', 'left', right(start) - target.width),
        edges.x === 'right' && matching('x', 'right', start.x + target.width),
        edges.y === 'top' && matching('y', 'top', bottom(start) - target.height),
        edges.y === 'bottom' && matching('y', 'bottom', start.y + target.height)
    ].filter((line)=>line !== false);
}
function wireLines(movingStart, wires) {
    return wires.map((wire)=>{
        const offset = {
            x: wire.mine.x - movingStart.x,
            y: wire.mine.y - movingStart.y
        };
        return {
            axis: 'y',
            anchor: 'top',
            value: wire.theirs.y - offset.y,
            kind: 'wire',
            guides: (box)=>[
                    {
                        kind: 'wire',
                        from: wire.theirs,
                        to: {
                            x: box.x + offset.x,
                            y: box.y + offset.y
                        }
                    }
                ]
        };
    });
}
export function buildSnapIndex(targets, options, moving) {
    const lines = {
        x: {},
        y: {}
    };
    function add(line) {
        const buckets = lines[line.axis][line.anchor] ??= new Map();
        const bucket = bucketOf(line.value);
        const sharing = buckets.get(bucket);
        if (sharing) sharing.push(line);
        else buckets.set(bucket, [
            line
        ]);
    }
    const regularTargets = targets.filter((target)=>!target.horizontalSpacingOnly);
    if (options.edges) for (const target of regularTargets)addEdgeLines(add, target, options.gap);
    if (options.spacing) {
        addSpacingLines(add, targets, 'x');
        if (!options.horizontalSpacingOnly) addSpacingLines(add, regularTargets, 'y');
    }
    if (options.wires && moving?.wires) wireLines(moving.movingStart, moving.wires).forEach(add);
    const resize = moving?.resize;
    if (options.edges && moving && resize) for (const target of resize.targets)sizeLines(moving.movingStart, resize.edges, target).forEach(add);
    return {
        lines
    };
}
function bucketOf(value) {
    return Math.floor(value / LINE_BUCKET_SIZE);
}
function* linesWithin(buckets, value, reach) {
    if (!buckets) return;
    const first = bucketOf(value - reach);
    const span = bucketOf(value + reach) - first;
    for (const lines of coveredBuckets(buckets, first, span))for (const line of lines)if (Math.abs(line.value - value) <= reach) yield line;
}
function coveredBuckets(buckets, first, span) {
    if (span >= buckets.size) return [
        ...buckets
    ].filter(([bucket])=>bucket >= first && bucket - first <= span).sort(([a], [b])=>a - b).map(([, lines])=>lines);
    const covered = [];
    for(let step = 0; step <= span; step++){
        const lines = buckets.get(first + step);
        if (lines) covered.push(lines);
    }
    return covered;
}
function candidatesFor(lines, box, anchors, reach, apply, fits) {
    const candidates = [];
    for (const anchor of anchors){
        const at = anchorValue(box, anchor);
        for (const line of linesWithin(lines[anchor], at, reach)){
            const delta = line.value - at;
            const next = apply(box, line.axis, delta);
            if (!fits(next) || line.isValid && !line.isValid(next)) continue;
            candidates.push({
                line,
                delta
            });
        }
    }
    return candidates;
}
function moved(box, axis, delta) {
    return axis === 'x' ? {
        ...box,
        x: box.x + delta
    } : {
        ...box,
        y: box.y + delta
    };
}
function better(a, b) {
    const priority = KIND_PRIORITY[a.line.kind] - KIND_PRIORITY[b.line.kind];
    if (priority !== 0) return priority > 0 ? a : b;
    return Math.abs(b.delta) < Math.abs(a.delta) ? b : a;
}
function pick(candidates, threshold, attached) {
    const entering = candidates.filter((c)=>Math.abs(c.delta) <= threshold.enter);
    const best = entering.length ? entering.reduce(better) : undefined;
    const held = candidates.find((c)=>c.line === attached);
    if (!held) return best;
    if (best && KIND_PRIORITY[best.line.kind] > KIND_PRIORITY[held.line.kind]) return best;
    return held;
}
const MOVE_ANCHORS = {
    x: [
        'left',
        'center',
        'right'
    ],
    y: [
        'top',
        'body',
        'middle',
        'bottom'
    ]
};
function boxDistance(a, b) {
    return Math.hypot(crossDistance(a, b, 'x'), crossDistance(a, b, 'y'));
}
function nearestAt(index, line, target, targetOf, distanceTo) {
    let nearest = line;
    let nearestDistance = distanceTo(target);
    const sameValue = linesWithin(index.lines[line.axis][line.anchor], line.value, ALIGNED_EPSILON);
    for (const other of sameValue){
        const otherTarget = targetOf(other);
        if (!otherTarget) continue;
        const distance = distanceTo(otherTarget);
        if (distance < nearestDistance) [nearest, nearestDistance] = [
            other,
            distance
        ];
    }
    return nearest;
}
function winnerGuides(index, { line }, box) {
    if (line.alignedWith) return nearestAt(index, line, line.alignedWith, (other)=>other.alignedWith, (target)=>crossDistance(box, target, line.axis)).guides(box);
    if (line.sizedLike) return nearestAt(index, line, line.sizedLike, (other)=>other.sizedLike, (target)=>boxDistance(box, target)).guides(box);
    return line.guides(box);
}
function holdsAt(winner, box) {
    return !winner.line.isValid || winner.line.isValid(box);
}
function solve(index, box, { threshold, attachment = {} }, anchors, apply, fits = ()=>true) {
    let snapped = box;
    const winners = {};
    function pickFor(axis, rejected) {
        const candidates = candidatesFor(index.lines[axis], snapped, anchors[axis], threshold.exit, apply, fits).filter((c)=>c.line !== rejected);
        const winner = pick(candidates, threshold, attachment[axis]);
        if (!winner) return;
        snapped = apply(snapped, axis, winner.delta);
        winners[axis] = winner;
    }
    pickFor('x');
    pickFor('y');
    const stale = winners.x;
    if (stale && !holdsAt(stale, snapped)) {
        snapped = apply(snapped, 'x', -stale.delta);
        delete winners.x;
        pickFor('x', stale.line);
        if (winners.y && !holdsAt(winners.y, snapped)) {
            snapped = apply(snapped, 'y', -winners.y.delta);
            delete winners.y;
        }
    }
    const chosen = [
        winners.x,
        winners.y
    ].filter((w)=>w !== undefined);
    const nextAttachment = {};
    if (winners.x) nextAttachment.x = winners.x.line;
    if (winners.y) nextAttachment.y = winners.y.line;
    const guides = chosen.flatMap((w)=>winnerGuides(index, w, snapped));
    return {
        box: snapped,
        attachment: nextAttachment,
        guides
    };
}
export function snapMove(index, box, frame) {
    return solve(index, box, frame, MOVE_ANCHORS, moved);
}
const RESIZE_ANCHORS = {
    left: [
        'left'
    ],
    right: [
        'right'
    ],
    top: [
        'top',
        'body'
    ],
    bottom: [
        'bottom'
    ]
};
function resizedEdge(edges) {
    return (box, axis, delta)=>{
        if (axis === 'x') {
            return edges.x === 'left' ? {
                ...box,
                x: box.x + delta,
                width: box.width - delta
            } : {
                ...box,
                width: box.width + delta
            };
        }
        return edges.y === 'top' ? {
            ...box,
            y: box.y + delta,
            height: box.height - delta
        } : {
            ...box,
            height: box.height + delta
        };
    };
}
export function snapResize(index, box, edges, frame, min = {
    width: 0,
    height: 0
}) {
    const anchors = {
        x: edges.x ? RESIZE_ANCHORS[edges.x] : [],
        y: edges.y ? RESIZE_ANCHORS[edges.y] : []
    };
    return solve(index, box, frame, anchors, resizedEdge(edges), (next)=>next.width >= min.width && next.height >= min.height);
}
const SEARCH_MARGIN = 0.5;
const EXIT_RATIO = 14 / 8;
export function snapSearchArea([x, y, width, height]) {
    const mx = width * SEARCH_MARGIN;
    const my = height * SEARCH_MARGIN;
    return [
        x - mx,
        y - my,
        width + 2 * mx,
        height + 2 * my
    ];
}
export function thresholdAt(scale, distance) {
    const zoom = scale || 1;
    return {
        enter: distance / zoom,
        exit: Math.round(distance * EXIT_RATIO) / zoom
    };
}
export function resizeEdgesOf(corner) {
    return {
        x: hasWestEdge(corner) ? 'left' : 'right',
        y: hasNorthEdge(corner) ? 'top' : 'bottom'
    };
}
