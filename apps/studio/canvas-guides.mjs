// SPDX-License-Identifier: AGPL-3.0-only
// Smart alignment guides for the single audio canvas.
import { buildSnapIndex, snapMove, thresholdAt } from '../../third_party/comfyui/snapSolver.js';

const THRESHOLD_PX = 6;
const EPS = 1e-9;

const finite = Number.isFinite;
const axes = ['x','y'];
const zoomOf = scale => finite(scale) && scale > 0 ? scale : 1;
const visual = ({x,y,w,h}) => ({x,y,width:w,height:h,titleHeight:0});

// Normalise a candidate box; returns null when any field is unusable.
// 整理候选盒；任一字段不可用时返回 null。
function box(value) {
  if (!value || typeof value !== 'object') return null;
  const { x, y, w, h } = value;
  if (![x, y, w, h].every(finite) || !w || !h) return null;
  if (!finite(x+Math.abs(w)) || !finite(y+Math.abs(h))) return null;
  return { x, y, w: Math.abs(w), h: Math.abs(h), frame: value.frame === true };
}

// Find the closest alignment on one axis within the screen-pixel tolerance.
// 在指定轴上寻找容差内最近的对齐；距离并列时保留先出现的候选。
function snapAxis(rect, boxes, axis, sizeKey, tolerance) {
  const start = rect[axis];
  const size = rect[sizeKey];
  const moveEdges = [start, start + size];
  const moveCenter = start + size / 2;
  let best = null;
  for (const target of boxes) {
    const targetStart = target[axis];
    const targetSize = target[sizeKey];
    const targetEdges = [targetStart, targetStart + targetSize];
    const targetCenter = targetStart + targetSize / 2;
    // Corresponding edges first, then cross edges, then centers.
    // 先同名边缘，再交叉边缘，最后中心对中心。
    const pairs = [
      [moveEdges[0], targetEdges[0]],
      [moveEdges[1], targetEdges[1]],
      [moveEdges[0], targetEdges[1]],
      [moveEdges[1], targetEdges[0]],
      [moveCenter, targetCenter]
    ];
    for (const [moving, fixed] of pairs) {
      const delta = fixed - moving;
      const distance = Math.abs(delta);
      if (distance > tolerance + EPS) continue;
      // Stable preference: nearest wins; ties keep the earlier pair/target.
      // 稳定优先：更近者胜；平局保留更早的配对或目标。
      if (!best || distance < best.distance - EPS) {
        best = { delta, distance, at: fixed, target };
      }
    }
  }
  return best;
}

// The next repeated slot may already be occupied, or another object may
// cut through one of the two measurements. A surrounding frame is not a
// wall between its own children. A moving group may enclose a pinned card.
function obstructed({x,y,width,height}, measurements, targets, enclosing) {
  const right=x+width, bottom=y+height;
  for (const t of targets) {
    const tx=t.x+t.w, ty=t.y+t.h;
    const container=t.frame && t.x<=x && t.y<=y && tx>=right && ty>=bottom;
    if (x<tx-EPS && t.x<right-EPS && y<ty-EPS && t.y<bottom-EPS) {
      if (x===t.x && y===t.y && right===tx && bottom===ty) return true;
      if (enclosing && x<=t.x && y<=t.y && right>=tx && bottom>=ty) continue;
      if (!container) return true;
    }
    for (const {axis,from,to,cross} of measurements) {
      const horizontal=axis==='x';
      const start=t[axis], end=horizontal?tx:ty;
      if (start>=to-EPS || end<=from+EPS || (container && start<from && end>to)) continue;
      if (horizontal ? t.y<cross && cross<ty : t.x<cross && cross<tx) return true;
    }
  }
  return false;
}

// The GPL solver already shipped for resize also handles equal spacing.
// Keep Studio's original edge/center tie order and cross-lane alignments.
// A gesture owns one fixed target snapshot and its hysteresis, never a timer.
export function startSmartSnap(targets, enclosing=false) {
  const list = Array.isArray(targets) ? targets.map(box).filter(Boolean) : [];
  let index, attachment;
  function reset() { attachment = undefined; }
  function snap(rect, scale, skip=false, pointer) {
    const moving = !skip && box(rect);
    if (!moving || !list.length) {
      reset();
      return { dx:0, dy:0, guides:[] };
    }
    if (list.length > 1) index ??= buildSnapIndex(list.map(visual),
      {edges:false, spacing:true, wires:false, gap:0});
    const threshold = thresholdAt(zoomOf(scale), THRESHOLD_PX);
    // Cards normally move in whole logical pixels. Test the actual pointer
    // before rounding so a six-pixel pull still enters at fractional zoom.
    const proposed = visual(moving);
    if (pointer) {
      proposed.x = pointer.x;
      proposed.y = pointer.y;
    }
    const result = index && snapMove(index, proposed, {threshold, attachment});
    attachment = result ? result.attachment : {};
    const placed = result ? result.box : proposed;
    const edges = {};
    function align(axis) {
      const hit = snapAxis(moving, list, axis, axis === 'x' ? 'w' : 'h', threshold.enter);
      if (hit) edges[axis] = hit;
      placed[axis] = moving[axis] + (hit?.delta ?? 0);
    }
    for (const axis of axes) if (!attachment[axis]) align(axis);

    // One edge correction can take the other axis out of its lane. Drop
    // invalid measurements and recheck the surviving axis on the final box.
    const measurements = {};
    function check(axis) {
      const line = attachment[axis];
      if (!line) return;
      if (line.isValid(placed)) {
        const pair = line.guides(placed);
        if (!obstructed(placed,pair,list,enclosing)) {
          measurements[axis] = pair;
          return;
        }
      }
      delete attachment[axis];
      align(axis);
      return true;
    }
    check('x');
    if (check('y')) check('x');

    const guides = [];
    for (const axis of axes) {
      if (attachment[axis]) guides.push(...measurements[axis]);
      const hit = edges[axis];
      if (!hit) continue;
      const {target,at} = hit;
      const other = axis === 'x' ? 'y' : 'x';
      const size = axis === 'x' ? 'h' : 'w';
      guides.push({axis, at, from:Math.min(placed[other],target[other]),
        to:Math.max(placed[other]+moving[size],target[other]+target[size])});
    }
    return {dx:placed.x-moving.x,dy:placed.y-moving.y,guides};
  }
  return {snap,reset};
}

export function smartSnap(rect, targets, scale) {
  return startSmartSnap(targets).snap(rect,scale);
}

// Freeze the same objects the move handler carries. Pinned selections are
// stationary targets. Reroutes extend the selection but are never targets.
export function startGuideDrag(cards, groups, bounds, movable, carry) {
  const items = new Map();
  for (const [id,card] of cards) items.set(id,box(card));
  for (const group of groups) items.set(group,{...bounds(group),frame:true});
  const all = new Set(movable);
  const primary = new Set();
  for (const item of carry?.primary ?? []) primary.add(item.group ?? item.id ?? item);
  for (const item of carry?.moved ?? []) {
    if (item.pos) {
      items.set(item,{x:item.pos[0],y:item.pos[1],w:0,h:0});
      all.add(item);
    } else all.add(item.group ?? item.id);
  }
  let scene;
  return (explicitOnly=false) => {
    const moving = explicitOnly ? primary : all;
    if (scene?.moving === moving) return scene;
    let x=Infinity, y=Infinity, right=-Infinity, bottom=-Infinity;
    const targets = [];
    for (const [id,r] of items) {
      if (!r) continue;
      if (!moving.has(id)) {
        if (r.w && r.h) targets.push(r);
        continue;
      }
      x=Math.min(x,r.x);
      y=Math.min(y,r.y);
      right=Math.max(right,r.x+r.w);
      bottom=Math.max(bottom,r.y+r.h);
    }
    // Ctrl changes which items move. Never reuse an attachment from the
    // previous set or re-read a position already changed by this drag.
    if (!finite(x)) return;
    const enclosing = moving.size>1 || primary.size>0;
    scene = {moving, rect:{x,y,w:right-x,h:bottom-y}, ...startSmartSnap(targets,enclosing)};
    return scene;
  };
}

// The existing guide layer is aria-hidden and ignores pointer events. Keep
// labels in logical units and their type and offsets in screen pixels.
export function gapElement({axis,from,to,cross},scale) {
  const horizontal = axis === 'x', zoom = zoomOf(scale);
  const line = document.createElement('i');
  line.className = 'fx-guide fx-gap';
  line.dataset.axis = axis;
  line.style.left = (horizontal ? from : cross)+'px';
  line.style.top = (horizontal ? cross : from)+'px';
  line.style.width = horizontal ? (to-from)+'px' : 'var(--guide-width)';
  line.style.height = horizontal ? 'var(--guide-width)' : (to-from)+'px';
  const label = document.createElement('span');
  label.textContent = String(Math.round(to-from));
  Object.assign(label.style,{position:'absolute',font:10/zoom+'px var(--mono)',color:'var(--a)',
    background:'var(--surface)',left:horizontal?'50%':5/zoom+'px',top:horizontal?-4/zoom+'px':'50%',
    transform:horizontal?'translate(-50%,-100%)':'translateY(-50%)'});
  line.append(label);
  return line;
}
