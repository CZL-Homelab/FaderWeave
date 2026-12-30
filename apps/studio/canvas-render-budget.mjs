// SPDX-License-Identifier: AGPL-3.0-only
// Dirty-region decision for the single-canvas wire layer. Pure module: no
// DOM, no timers, no audio, no growth beyond the caller's own bounded maps.
// 画布线层脏区判定：纯函数，无 DOM、无定时器、不触碰音频。
//
// canvas-board.place() runs on every render, but cable geometry only depends
// on card and bus-sum positions, channel boxes, card visibility, cable bends
// and the line-visibility flags. When none of those inputs changed since the
// last applied redraw, the previously measured paths are still exact and the
// remeasurement (with its layout reads) can be skipped without any observable
// difference. This module keeps the last applied signature of those inputs
// and reports whether the next place() must remeasure.
//
// Bounded inputs: channel boxes track the session size, bends are capped by
// the wire layer (512) and flags by appearance() (1024). Map signatures sort
// keys so a journal restore that reorders entries cannot force a redraw, and
// an unusable value serialises to a distinct marker so it always redraws.
const finite = point => Boolean(point) && Number.isFinite(point.x) && Number.isFinite(point.y);
const pointText = point => finite(point) ? point.x + ',' + point.y : '!';
const boxText = box => finite(box) && Number.isFinite(box.w) && Number.isFinite(box.h)
  ? box.x + ',' + box.y + ',' + box.w + ',' + box.h : '!';
const pointsText = points => Array.isArray(points) ? points.map(pointText).join(';') : '!';
const flagText = value => value && typeof value === 'object'
  ? Object.keys(value).sort().map(key => key + ':' + String(value[key])).join(',') : '!';

function sortedEntries(entries) {
  return [...entries].sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0);
}
function mapSignature(entries, value) {
  let text = String(entries.length);
  for (const [key, item] of sortedEntries(entries)) text += '|' + key + '=' + value(item);
  return text;
}

export function wireGeometryBudget() {
  let seen = null;
  const sums = new Map();
  return {
    // Record one bus sum's applied position. Returns true when it moved,
    // which changes every cable anchored at that sum.
    sumMoved(scope, x, y) {
      const signature = x + ',' + y;
      if (sums.get(scope) === signature) return false;
      sums.set(scope, signature);
      return true;
    },
    // True when the wire layer must remeasure: the first pass, a layout
    // reset, a visibility change, a moved sum, or changed channel boxes,
    // bends or flags. locations is a plain object of channel boxes; bends and
    // flags are the visual maps. Omitted maps are treated as unchanged.
    redrawNeeded({reset=false, hiddenChanged=false, sumChanged=false,
      locations=null, bends=null, flags=null}={}) {
      let signature = '';
      if (locations) signature += 'L' + mapSignature(Object.entries(locations), box => boxText(box));
      if (bends) signature += 'B' + mapSignature(bends, pointsText);
      if (flags) signature += 'F' + mapSignature(flags, flagText);
      const needed = seen === null || reset || hiddenChanged || sumChanged || signature !== seen;
      if (needed) seen = signature;
      return needed;
    },
    // Forget the applied state; the next place() remeasures everything.
    invalidate() {
      seen = null;
      sums.clear();
    }
  };
}
