// SPDX-License-Identifier: GPL-3.0-only
// ComfyUI_frontend contributors, f139c90ddbb00255dc312dc386aeea0af560311e
// packages/graph-model/src/arrange/selectionResize.ts
// 2026-12-30 FaderWeave contributors converted TypeScript to JS with Node 24.
// See THIRD_PARTY_NOTICES.md and LICENSES/GPL-3.0-only.txt.

function overlap(a, b) {
    return Math.max(0, Math.min(a.end, b.end) - Math.max(a.start, b.start));
}
function lengthOf({ start, end }) {
    return end - start;
}
function covers(zone, slice) {
    return zone.start <= slice.start && slice.end <= zone.end;
}
function isMoveOnly(item) {
    return item.minLength === undefined;
}
function sum(values) {
    return values.reduce((total, value)=>total + value, 0);
}
function runningTotals(values) {
    const totals = [
        0
    ];
    for (const value of values)totals.push(totals[totals.length - 1] + value);
    return totals;
}
function facingGaps(items) {
    return items.flatMap((a)=>{
        const ahead = items.filter((b)=>b !== a && b.along.end > a.along.end && overlap(a.across, b.across) > 0);
        return ahead.flatMap((b)=>{
            const gap = {
                start: a.along.end,
                end: b.along.start
            };
            if (lengthOf(gap) <= 0) return [];
            const facing = {
                start: Math.max(a.across.start, b.across.start),
                end: Math.min(a.across.end, b.across.end)
            };
            const interrupted = ahead.some((c)=>c !== b && overlap(c.across, facing) > 0 && overlap(c.along, gap) > 0);
            return interrupted ? [] : [
                gap
            ];
        });
    });
}
function elasticSlices(items) {
    const cuts = [
        ...new Set(items.flatMap(({ along })=>[
                along.start,
                along.end
            ]))
    ].sort((a, b)=>a - b);
    const moveOnly = items.filter(isMoveOnly).map(({ along })=>along);
    const resizable = items.filter((item)=>!isMoveOnly(item)).map(({ along })=>along);
    const rigid = [
        ...facingGaps(items),
        ...moveOnly
    ];
    return cuts.slice(1).map((end, i)=>({
            start: cuts[i],
            end
        })).filter((slice)=>resizable.some((zone)=>covers(zone, slice)) && !rigid.some((zone)=>covers(zone, slice)));
}
function floorsOf(lengths, demands) {
    const floors = new Map();
    function neededScale({ from, to, kept }) {
        let settled = 0;
        let pending = 0;
        for(let slice = from; slice < to; slice++){
            const floor = floors.get(slice);
            if (floor === undefined) pending += lengths[slice];
            else settled += lengths[slice] * floor;
        }
        return pending > 0 ? (kept - settled) / pending : -Infinity;
    }
    let open = demands;
    while(open.length){
        const needs = open.map(neededScale);
        const level = Math.min(1, Math.max(0, ...needs));
        if (level === 0) break;
        open.forEach(({ from, to }, i)=>{
            if (needs[i] < level) return;
            for(let slice = from; slice < to; slice++)if (!floors.has(slice)) floors.set(slice, level);
        });
        open = open.filter((_, i)=>needs[i] < level);
    }
    return lengths.map((_, slice)=>floors.get(slice) ?? 0);
}
function sharedScale(stretches, target) {
    let floored = 0;
    let free = sum(stretches.map(({ length })=>length));
    for (const { length, floor } of [
        ...stretches
    ].sort((a, b)=>b.floor - a.floor)){
        const scale = (target - floored) / free;
        if (scale >= floor) return scale;
        floored += length * floor;
        free -= length;
    }
    return 0;
}
function axisResizer(items, edge) {
    if (!edge) return ()=>items.map(()=>({
                shift: 0,
                growth: 0
            }));
    const slices = elasticSlices(items);
    const lengths = slices.map(lengthOf);
    const runs = items.map(({ along })=>({
            from: slices.filter((slice)=>slice.end <= along.start).length,
            to: slices.filter((slice)=>slice.end <= along.end).length
        }));
    const floors = floorsOf(lengths, items.flatMap(({ along, minLength }, i)=>{
        if (minLength === undefined) return [];
        const elastic = sum(lengths.slice(runs[i].from, runs[i].to));
        return [
            {
                ...runs[i],
                kept: minLength - (lengthOf(along) - elastic)
            }
        ];
    }));
    const stretches = lengths.map((length, i)=>({
            length,
            floor: floors[i]
        }));
    const total = sum(lengths);
    return (delta)=>{
        const scale = sharedScale(stretches, total + (edge === 'end' ? delta : -delta));
        const grown = runningTotals(stretches.map(({ length, floor })=>length * (Math.max(scale, floor) - 1)));
        const anchored = edge === 'end' ? 0 : grown[stretches.length];
        return runs.map(({ from, to })=>({
                shift: grown[from] - anchored,
                growth: grown[to] - grown[from]
            }));
    };
}
function intervalOf(start, length) {
    return {
        start,
        end: start + length
    };
}
export function selectionResizer(boxes, edges) {
    const resizeColumns = axisResizer(boxes.map((box)=>({
            along: intervalOf(box.x, box.width),
            across: intervalOf(box.y, box.height),
            minLength: box.moveOnly ? undefined : box.minWidth
        })), edges.x);
    const resizeRows = axisResizer(boxes.map((box)=>({
            along: intervalOf(box.y, box.height),
            across: intervalOf(box.x, box.width),
            minLength: box.moveOnly ? undefined : box.minHeight
        })), edges.y);
    return (delta)=>{
        const columns = resizeColumns(delta.x);
        const rows = resizeRows(delta.y);
        return boxes.map((box, i)=>({
                x: box.x + columns[i].shift,
                y: box.y + rows[i].shift,
                width: box.width + columns[i].growth,
                height: box.height + rows[i].growth
            }));
    };
}
