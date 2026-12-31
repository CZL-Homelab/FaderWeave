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
// keys and length-prefix them, so entry order cannot force a redraw and key
// delimiters cannot collide.
//
// Fail-open: unusable geometry (a non-list bend, a non-finite point, box,
// flag value or sum position) is never a valid applied signature. Any such
// value requests a remeasurement on every pass and forgets the last applied
// signature, so the next valid geometry remeasures again before identical
// valid renders may skip. A bad pass applies whatever the reader measured;
// only a clean pass can vouch for its signature.
const finite = point => Boolean(point) && Number.isFinite(point.x) && Number.isFinite(point.y);
const pointText = point => finite(point) ? point.x + ',' + point.y : null;
const boxText = box => finite(box) && Number.isFinite(box.w) && Number.isFinite(box.h)
  ? box.x + ',' + box.y + ',' + box.w + ',' + box.h : null;
// A bend list is usable only when every point is. null marks unusable.
function pointsText(points) {
  if (!Array.isArray(points)) return null;
  let text = '';
  for (const point of points) {
    const value = pointText(point);
    if (value === null) return null;
    text += (text ? ';' : '') + value;
  }
  return text;
}
// A flag value is usable only when it is a plain object of primitives; nested
// or callable values would serialise ambiguously and count as unusable.
function flagText(value) {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return null;
  let text = '';
  for (const key of Object.keys(value).sort()) {
    const item = value[key];
    if (item === null || typeof item === 'object' || typeof item === 'function') return null;
    text += (text ? ',' : '') + key + ':' + String(item);
  }
  return text;
}

function sortedEntries(entries) {
  return [...entries].sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0);
}
// Serialise one map. Returns the signature text and whether any entry was
// unusable. Keys are length-prefixed so no key/value split can collide.
function mapSignature(entries, value) {
  let text = String(entries.length);
  let malformed = false;
  for (const [key, item] of sortedEntries(entries)) {
    const serialized = value(item);
    if (serialized === null) {
      malformed = true;
      continue;
    }
    text += '|' + key.length + ':' + key + '=' + serialized;
  }
  return { text, malformed };
}

export function wireGeometryBudget() {
  let seen = null;
  const sums = new Map();
  return {
    // Record one bus sum's applied position. Returns true when it moved,
    // which changes every cable anchored at that sum. Unusable positions
    // fail open: they always report moved and forget the stored position,
    // so a later valid position remeasures even when it repeats the one
    // from before the invalid pass.
    sumMoved(scope, x, y) {
      if (!Number.isFinite(x) || !Number.isFinite(y)) {
        sums.delete(scope);
        return true;
      }
      const signature = x + ',' + y;
      if (sums.get(scope) === signature) return false;
      sums.set(scope, signature);
      return true;
    },
    // True when the wire layer must remeasure: the first pass, a layout
    // reset, a visibility change, a moved sum, changed channel boxes, bends
    // or flags, or any unusable geometry input. locations is a plain object
    // of channel boxes; bends and flags are the visual maps. Omitted maps
    // are treated as unchanged.
    redrawNeeded({reset=false, hiddenChanged=false, sumChanged=false,
      locations=null, bends=null, flags=null}={}) {
      let signature = '';
      let malformed = false;
      if (locations) {
        const part = mapSignature(Object.entries(locations), box => boxText(box));
        signature += 'L' + part.text;
        malformed ||= part.malformed;
      }
      if (bends) {
        const part = mapSignature(bends, pointsText);
        signature += 'B' + part.text;
        malformed ||= part.malformed;
      }
      if (flags) {
        const part = mapSignature(flags, flagText);
        signature += 'F' + part.text;
        malformed ||= part.malformed;
      }
      // Fail-open: an unusable input applies unknown geometry, so it always
      // remeasures and invalidates the last applied signature.
      if (malformed) {
        seen = null;
        return true;
      }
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
