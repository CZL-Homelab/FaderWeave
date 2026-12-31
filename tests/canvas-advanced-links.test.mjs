// SPDX-License-Identifier: AGPL-3.0-only
// Advanced cable gesture checks for the single-layer canvas.
// 高级线缆手势检查：仅合成数据，无设备、无浏览器。
//
// Gesture contract provenance: ComfyUI_frontend at
// f139c90ddbb00255dc312dc386aeea0af560311e, src/lib/litegraph/src/
// LGraphCanvas.ts (case 'reroute' / case 'link'), canvas/LinkConnector.ts
// (dragFromReroute, dragFromLinkSegment) and renderer/core/canvas/
// useAutoPan.ts (already extracted as third_party/comfyui/edgePan.js).
// A plain button 0 press on a reroute point moves the point; Shift turns the
// same press into a branch drag from the wire source. Reroute drags reuse the
// shared edge pan curve. These Node tests drive the real canvas-wires and
// canvas-cables entry points through a minimal synthetic DOM; the browser
// gesture checks remain the full visual acceptance path.
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasCables } from '../apps/studio/canvas-cables.mjs';
import { appearance, canvasWires, knotGesture } from '../apps/studio/canvas-wires.mjs';
import { beginVisual, restoreVisual } from '../apps/studio/canvas-journal.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { createNode, emptyGraph, validateGraph, withRecorder } from '../packages/routes/workflow.mjs';

// ---------------------------------------------------------------------------
// Minimal synthetic DOM. Only the surface the cable modules touch.
// ---------------------------------------------------------------------------
let clock = 0;
class ClassList {
  constructor() { this.set = new Set(); }
  add(...names) { for (const n of names) this.set.add(n); }
  remove(...names) { for (const n of names) this.set.delete(n); }
  contains(name) { return this.set.has(name); }
  toggle(name, force) {
    const on = force === undefined ? !this.set.has(name) : !!force;
    if (on) this.set.add(name); else this.set.delete(name);
    return on;
  }
}
const parsePart = part => {
  const m = part.trim().match(/^([a-zA-Z][\w-]*)?((?:\.[\w-]+|\[[\w-]+(?:="[^"]*")?\])*)$/);
  if (!m) throw new Error('unsupported selector: ' + part);
  return {
    tag: m[1]?.toLowerCase(),
    classes: [...m[2].matchAll(/\.([\w-]+)/g)].map(x => x[1]),
    attrs: [...m[2].matchAll(/\[([\w-]+)(?:="([^"]*)")?\]/g)].map(x => [x[1], x[2]])
  };
};
const matches = (el, sel) => sel.split(',').some(part => {
  const { tag, classes, attrs } = parsePart(part);
  if (tag && el.tagName !== tag) return false;
  for (const c of classes) if (!el.classList.contains(c)) return false;
  for (const [key, value] of attrs) {
    if (key.startsWith('data-')) {
      const name = key.slice(5).replace(/-([a-z])/g, (_, c) => c.toUpperCase());
      if (value === undefined ? el.dataset[name] === undefined : String(el.dataset[name]) !== value) return false;
    } else if (value === undefined ? el.getAttribute(key) === null : el.getAttribute(key) !== value) return false;
  }
  return true;
});
class El {
  constructor(tag, namespaceURI = 'http://www.w3.org/1999/xhtml') {
    this.tagName = tag;
    this.namespaceURI = namespaceURI;
    this.classList = new ClassList();
    this.dataset = {};
    this.style = {};
    this.attributes = {};
    this.children = [];
    this.parentNode = null;
    this._listeners = new Map();
    this._captures = new Set();
    this.textContent = '';
    this.isConnected = true;
    this.offsetWidth = 1200;
    this.offsetHeight = 800;
  }
  append(child) { child.parentNode = this; this.children.push(child); return child; }
  remove() {
    const i = this.parentNode?.children.indexOf(this);
    if (i >= 0) this.parentNode.children.splice(i, 1);
    this.parentNode = null;
  }
  setAttribute(key, value) {
    this.attributes[key] = String(value);
    if (key.startsWith('data-')) {
      const name = key.slice(5).replace(/-([a-z])/g, (_, c) => c.toUpperCase());
      this.dataset[name] = String(value);
    }
  }
  getAttribute(key) { return this.attributes[key] ?? null; }
  *descendants() { for (const c of this.children) { yield c; yield* c.descendants(); } }
  matches(sel) { return matches(this, sel); }
  closest(sel) { for (let n = this; n; n = n.parentNode) if (n.matches(sel)) return n; return null; }
  querySelector(sel) { for (const e of this.descendants()) if (e.matches(sel)) return e; return null; }
  querySelectorAll(sel) { return [...this.descendants()].filter(e => e.matches(sel)); }
  addEventListener(type, fn, opts = {}) {
    if (!this._listeners.has(type)) this._listeners.set(type, []);
    this._listeners.get(type).push(fn);
    if (opts.signal) {
      const done = () => this.removeEventListener(type, fn);
      if (opts.signal.aborted) done();
      else opts.signal.addEventListener('abort', done, { once: true });
    }
  }
  removeEventListener(type, fn) {
    const list = this._listeners.get(type);
    const i = list?.indexOf(fn);
    if (i >= 0) list.splice(i, 1);
  }
  contains(el) { return this === el || [...this.descendants()].includes(el); }
  setPointerCapture(id) { this._captures.add(id); }
  hasPointerCapture(id) { return this._captures.has(id); }
  releasePointerCapture(id) { this._captures.delete(id); }
  getBoundingClientRect() { return { left: 0, top: 0, right: this.offsetWidth, bottom: this.offsetHeight, width: this.offsetWidth, height: this.offsetHeight }; }
  getClientRects() { return [{}]; }
  focus() {}
  scrollIntoView() {}
}
const fire = (el, type, props = {}) => {
  const event = {
    type, target: el, button: 0, shiftKey: false, altKey: false, ctrlKey: false, metaKey: false,
    clientX: 0, clientY: 0, pointerId: 7, detail: 1, timeStamp: ++clock, key: '',
    preventDefault() { this.defaultPrevented = true; },
    stopPropagation() { this.propagationStopped = true; },
    stopImmediatePropagation() { this.propagationStopped = true; this.immediate = true; }
  };
  Object.assign(event, props);
  for (let node = el; node; node = node.parentNode) {
    for (const fn of [...(node._listeners.get(type) ?? [])]) {
      if (event.immediate) break;
      fn.call(node, event);
      if (event.propagationStopped) return event;
    }
  }
  return event;
};

// Request animation frames stay under test control for the edge pan check.
const rafCbs = new Map();
let rafId = 0;
globalThis.requestAnimationFrame = cb => { rafCbs.set(++rafId, cb); return rafId; };
globalThis.cancelAnimationFrame = id => { rafCbs.delete(id); };
const runFrame = () => {
  const first = [...rafCbs][0];
  if (!first) return false;
  rafCbs.delete(first[0]);
  first[1](performance.now());
  return true;
};
const doc = {
  hidden: false,
  pointTarget: null,
  _listeners: new Map(),
  createElementNS: (ns, tag) => new El(tag, ns),
  elementFromPoint: () => doc.pointTarget,
  addEventListener(type, fn) {
    if (!doc._listeners.has(type)) doc._listeners.set(type, []);
    doc._listeners.get(type).push(fn);
  },
  removeEventListener(type, fn) {
    const list = doc._listeners.get(type);
    const i = list?.indexOf(fn);
    if (i >= 0) list.splice(i, 1);
  }
};
globalThis.document = doc;
const win = {
  _listeners: new Map(),
  addEventListener(type, fn) {
    if (!win._listeners.has(type)) win._listeners.set(type, []);
    win._listeners.get(type).push(fn);
  },
  removeEventListener(type, fn) {
    const list = win._listeners.get(type);
    const i = list?.indexOf(fn);
    if (i >= 0) list.splice(i, 1);
  }
};
globalThis.window = win;

// ---------------------------------------------------------------------------
// Synthetic scene: src -> n1 -> n2 -> n3 -> out plus n2 -> n4 (mix, port B free).
// The n2 -> n3 wire carries the reroute point under test.
// ---------------------------------------------------------------------------
const SCOPE = 'bus.A1';
function scene() {
  const graph = emptyGraph();
  graph.links = [];
  for (const kind of ['gain', 'highpass', 'delay', 'mix']) graph.nodes.push(createNode(graph, kind, 100, 100));
  for (const link of [
    { from: 'src', to: 'n1', port: 0 }, { from: 'n1', to: 'n2', port: 0 },
    { from: 'n2', to: 'n3', port: 0 }, { from: 'n3', to: 'out', port: 0 },
    { from: 'n2', to: 'n4', port: 0 }
  ]) graph.links.push(link);
  const racks = new Map([[SCOPE, graph]]);

  const viewport = new El('div');
  viewport.classList.add('viewport');
  viewport.scrollLeft = 0;
  viewport.scrollTop = 0;
  viewport.scrollBy = function (dx, dy) { this.scrollLeft += dx; this.scrollTop += dy; };
  const board = new El('div');
  board.classList.add('board');
  board.getBoundingClientRect = () => ({
    left: -viewport.scrollLeft, top: -viewport.scrollTop,
    right: 1200 - viewport.scrollLeft, bottom: 800 - viewport.scrollTop,
    width: 1200, height: 800
  });
  viewport.append(board);
  const layer = new El('svg', 'http://www.w3.org/2000/svg');
  board.append(layer);

  const links = graph.links.map(link => {
    const group = new El('g', layer.namespaceURI);
    group.classList.add('wire', 'fx-arc');
    group.dataset.scope = SCOPE;
    group.dataset.from = link.from;
    group.dataset.to = link.to;
    group.dataset.port = String(link.port);
    for (const name of ['under', 'line', 'hit']) {
      const path = new El('path', layer.namespaceURI);
      path.classList.add(name);
      group.append(path);
    }
    layer.append(group);
    return { scope: SCOPE, group, link };
  });
  const ports = new Map();
  for (const node of graph.nodes.filter(n => n.id !== 'src' && n.id !== 'out')) {
    const card = new El('div');
    card.classList.add('fx-card');
    card.dataset.scope = SCOPE;
    card.dataset.fxKey = SCOPE + '/' + node.id;
    card.dataset.kind = node.kind;
    const make = which => {
      const port = new El('div');
      port.classList.add('fx-port');
      port.dataset.port = which;
      card.append(port);
      ports.set(node.id + ':' + which, port);
    };
    make('out'); make('a');
    if (node.kind === 'mix') make('b');
    board.append(card);
  }
  const order = ['src', 'n1', 'n2', 'n3', 'n4', 'out'];
  const anchor = (scope, id, out, port = 0) =>
    ({ x: 60 + order.indexOf(id) * 160, y: 200 + (out ? 0 : port * 22) });

  const visual = appearance({}, racks);
  const layout = { restore: rows => restored.push(rows) };
  const restored = [];
  const records = [];
  const beginBend = () => {
    const end = beginVisual(layout, [visual.bends]);
    return () => end((l, before, after) => records.push({ before, after }));
  };
  const wires = canvasWires({ board, layer, anchor, visual, links, beginBend });
  const commands = [], errors = [], searches = [], fans = [];
  const cables = canvasCables({
    board, view: { layer, anchor, wires }, racks,
    edge: () => ({ sourceNode: 'm:mic', destinationNode: 'm:player' }),
    editable: () => true,
    command: (op, keys, args = {}) => commands.push({ op, keys, args }),
    error: () => errors.push(true),
    search: (e, scope, args) => searches.push({ scope, args }),
    previewFan: (e, origin, replacement, targets) => fans.push({ from: origin?.id, replacement, targets })
  });
  const row = from => links.find(r => r.link.from === from).group;
  const knot = (group, index = 0) =>
    group.children.find(c => c.classList.contains('fx-knot') && c.dataset.index === String(index));
  const dragFrom = (el, props) => {
    fire(el, 'pointerdown', { button: 0, ...props });
    fire(el, 'pointermove', { clientX: (props?.clientX ?? 0) + 40, clientY: (props?.clientY ?? 0) + 20, ...props });
  };
  return { graph, racks, viewport, board, layer, links, ports, anchor, visual, layout,
    restored, records, wires, cables, commands, errors, searches, fans, row, knot, dragFrom };
}
test('knotGesture encodes the pinned upstream reroute grab contract', () => {
  assert.equal(knotGesture({ button: 0, shiftKey: false, knot: true }), 'move');
  assert.equal(knotGesture({ button: 0, shiftKey: true, knot: true }), 'branch');
  assert.equal(knotGesture({ button: 2, shiftKey: true, knot: true }), null);
  assert.equal(knotGesture({ button: 0, shiftKey: true, knot: false }), null);
  assert.equal(knotGesture(), null);
  assert.equal(knotGesture(null), null);
  assert.equal(knotGesture({ knot: true }), 'move'); // defaults: button 0, no Shift
});

test('a plain drag on a reroute point moves only geometry and records one undo delta', () => {
  const s = scene();
  const group = s.row('n2');
  s.wires.bend(group, { clientX: 300, clientY: 260 });
  const inserted = s.knot(group);
  assert.ok(inserted, 'the reroute point renders on the wire');
  assert.equal(s.records.length, 1);
  assert.equal(s.records[0].after.changes.length, 1);

  fire(inserted, 'pointerdown', { button: 0, clientX: 300, clientY: 260 });
  assert.equal(s.wires.busy(), true);
  assert.equal(inserted._captures.has(7), true);
  assert.equal(s.board.classList.contains('fx-wiring'), false, 'a point drag is not a cable drag');
  const key = s.wires.reroutes()[0].key;
  const before = s.visual.bends.get(key)[0];
  fire(inserted, 'pointermove', { clientX: 380, clientY: 320 });
  const moved = s.visual.bends.get(key)[0];
  assert.ok(moved.x > before.x && moved.y > before.y, 'the point follows the pointer');
  assert.equal(+s.knot(group).getAttribute('cx'), moved.x);
  assert.equal(s.commands.length, 0, 'no cable command comes from a point drag');
  fire(inserted, 'pointerup', { clientX: 380, clientY: 320 });
  assert.equal(s.wires.busy(), false);
  assert.equal(s.records.length, 2, 'one undo entry per gesture');

  // A cancelled drag restores the previous geometry and adds no delta.
  const snapshot = structuredClone(s.visual.bends.get(key));
  fire(inserted, 'pointerdown', { button: 0, clientX: 380, clientY: 320 });
  fire(inserted, 'pointermove', { clientX: 100, clientY: 100 });
  fire(inserted, 'pointercancel', {});
  assert.deepEqual(s.visual.bends.get(key), snapshot);
  assert.equal(s.records.length, 2);
});

test('Shift+drag from a reroute point branches a new cable from the wire source', () => {
  const s = scene();
  const group = s.row('n2');
  s.wires.bend(group, { clientX: 300, clientY: 260 });
  const point = s.knot(group);
  doc.pointTarget = s.ports.get('n4:b');
  fire(point, 'pointerdown', { button: 0, shiftKey: true, clientX: 300, clientY: 260 });
  assert.equal(point._captures.size, 0, 'Shift leaves the point to the cable gesture');
  assert.equal(s.wires.busy(), false);
  assert.equal(s.board.classList.contains('fx-wiring'), true);
  assert.ok(s.layer.children.some(c => c.classList.contains('fx-ghost')), 'a preview ghost appears');
  fire(group, 'pointermove', { clientX: 700, clientY: 400 });
  fire(group, 'pointerup', { clientX: 700, clientY: 400 });
  assert.deepEqual(s.commands, [{ op: 'link', keys: [SCOPE], args: { from: 'n2', to: 'n4', port: 1 } }]);
  assert.equal(s.errors.length, 0);
  assert.equal(s.layer.children.some(c => c.classList.contains('fx-ghost')), false, 'the ghost is removed');
  assert.equal(s.board.classList.contains('fx-wiring'), false);
  assert.equal(s.visual.bends.size, 1, 'branching never touches the reroute geometry');
  assert.equal(s.records.length, 1, 'the insert stays a separate, undoable visual edit');

  // The recorded plan passes the real edit layer: valid, acyclic, single input.
  const next = editCanvas(structuredClone(s.graph), 'link', [], s.commands[0].args);
  assert.equal(validateGraph(next), true);
  assert.ok(next.links.some(l => l.from === 'n2' && l.to === 'n4' && l.port === 1));
  assert.deepEqual(s.graph.links, s.racks.get(SCOPE).links, 'the scene graph itself is untouched');
});

test('a branch from a reroute point rejects cycles and keeps the recorder untouchable', () => {
  const s = scene();
  const group = s.row('n2');
  s.wires.bend(group, { clientX: 300, clientY: 260 });
  doc.pointTarget = s.ports.get('n1:a'); // n1 already feeds n2: a cycle.
  fire(s.knot(group), 'pointerdown', { button: 0, shiftKey: true, clientX: 300, clientY: 260 });
  fire(group, 'pointermove', { clientX: 200, clientY: 240 });
  fire(group, 'pointerup', { clientX: 200, clientY: 240 });
  assert.equal(s.commands.length, 0, 'a cyclic drop is rejected before any command');
  assert.equal(s.errors.length, 1);
  assert.equal(s.visual.bends.size, 1);

  assert.throws(() => editCanvas(structuredClone(s.graph), 'link', [], { from: 'n2', to: 'n1', port: 0 }), /Cycle/);
  const recorded = withRecorder(structuredClone(s.graph));
  assert.throws(() => editCanvas(recorded, 'link', [], { from: 'n2', to: 'rec', port: 0 }));
  assert.equal(validateGraph(s.graph), true, 'the scene graph is unchanged by rejected plans');
});

test('a branch dropped on empty canvas offers the wire source as branchFrom', () => {
  const s = scene();
  const group = s.row('n2');
  s.wires.bend(group, { clientX: 300, clientY: 260 });
  doc.pointTarget = s.board;
  fire(s.knot(group), 'pointerdown', { button: 0, shiftKey: true, clientX: 300, clientY: 260 });
  fire(group, 'pointermove', { clientX: 900, clientY: 600 });
  fire(group, 'pointerup', { clientX: 900, clientY: 600 });
  assert.deepEqual(s.searches, [{ scope: SCOPE, args: { branchFrom: 'n2' } }]);
  assert.equal(s.commands.length, 0);
  assert.equal(s.errors.length, 0);
});

test('a reroute drag reuses the shared edge pan and stops with the gesture', () => {
  const s = scene();
  const group = s.row('n2');
  s.wires.bend(group, { clientX: 300, clientY: 260 });
  const point = s.knot(group);

  // Away from any edge: no pan frame is ever scheduled.
  fire(point, 'pointerdown', { button: 0, clientX: 300, clientY: 260 });
  fire(point, 'pointermove', { clientX: 600, clientY: 400 });
  assert.equal(rafCbs.size, 0);
  fire(point, 'pointerup', { clientX: 600, clientY: 400 });

  // Held near the right edge: the viewport scrolls and the point follows.
  fire(point, 'pointerdown', { button: 0, clientX: 1180, clientY: 400 });
  fire(point, 'pointermove', { clientX: 1180, clientY: 400 });
  assert.equal(rafCbs.size, 1, 'one pending pan frame while the edge is held');
  assert.equal(runFrame(), true);
  assert.ok(s.viewport.scrollLeft > 0, 'the viewport scrolls toward the edge');
  const followed = s.visual.bends.get(s.wires.reroutes()[0].key)[0];
  assert.ok(followed.x > 1180, 'the point keeps following the held pointer');
  fire(point, 'pointerup', { clientX: 1180, clientY: 400 });
  assert.equal(rafCbs.size, 0, 'release stops the pan');
  assert.equal(s.wires.busy(), false);

  // Blur cancels the whole gesture like any other lost pointer.
  fire(point, 'pointerdown', { button: 0, clientX: 1180, clientY: 400 });
  fire(point, 'pointermove', { clientX: 1180, clientY: 400 });
  for (const fn of [...(win._listeners.get('blur') ?? [])]) fn({});
  assert.equal(s.wires.busy(), false);
  assert.equal(rafCbs.size, 0);
});

test('a Shift press on a second reroute point is rejected while a point drag runs', () => {
  const s = scene();
  const a = s.row('n2'), b = s.row('n3');
  s.wires.bend(a, { clientX: 300, clientY: 260 });
  s.wires.bend(b, { clientX: 500, clientY: 260 });
  const first = s.knot(a);
  fire(first, 'pointerdown', { button: 0, clientX: 300, clientY: 260 });
  assert.equal(s.wires.busy(), true);
  fire(s.knot(b), 'pointerdown', { button: 0, shiftKey: true, clientX: 500, clientY: 260 });
  assert.equal(s.board.classList.contains('fx-wiring'), false, 'no second gesture starts');
  assert.equal(s.layer.children.some(c => c.classList.contains('fx-ghost')), false);
  fire(first, 'pointermove', { clientX: 340, clientY: 300 });
  fire(first, 'pointerup', { clientX: 340, clientY: 300 });
  assert.equal(s.wires.busy(), false);
  assert.equal(s.commands.length, 0);
  assert.equal(s.visual.bends.size, 2, 'both wires keep exactly one point each');
});

test('undo restores inserted and removed reroute points through the real journal', () => {
  const s = scene();
  const group = s.row('n2');
  const key = s.visual.wire(SCOPE, s.links.find(r => r.link.from === 'n2').link);
  assert.equal(s.visual.bends.has(key), false);

  s.wires.bend(group, { clientX: 300, clientY: 260 });
  assert.equal(s.records.length, 1);
  assert.equal(s.visual.bends.get(key).length, 1);
  restoreVisual(s.records[0].before);
  assert.equal(s.visual.bends.has(key), false, 'undo removes the inserted point');

  s.wires.bend(group, { clientX: 300, clientY: 260 });
  s.wires.bend(group, { clientX: 340, clientY: 280 }, 0);
  assert.equal(s.records.length, 3);
  assert.equal(s.visual.bends.has(key), false, 'removing the last point clears the wire entry');
  restoreVisual(s.records[2].before);
  assert.equal(s.visual.bends.get(key).length, 1, 'undo of the removal restores the point');
  restoreVisual(s.records[2].after);
  assert.equal(s.visual.bends.has(key), false, 'redo of the removal clears it again');
  assert.equal(s.restored.length, 0, 'beginVisual alone never restores; the host record does');
});

test('Shift+drag on a cable body still branches and a plain body press does nothing', () => {
  const s = scene();
  const group = s.row('n2');
  const hit = group.querySelector('.hit');
  fire(hit, 'pointerdown', { button: 0, clientX: 400, clientY: 240 });
  assert.equal(s.board.classList.contains('fx-wiring'), false, 'a plain press never starts a cable drag');
  assert.equal(s.commands.length, 0);

  doc.pointTarget = s.ports.get('n4:b');
  fire(hit, 'pointerdown', { button: 0, shiftKey: true, clientX: 400, clientY: 240 });
  assert.equal(s.board.classList.contains('fx-wiring'), true);
  fire(group, 'pointermove', { clientX: 700, clientY: 400 });
  fire(group, 'pointerup', { clientX: 700, clientY: 400 });
  assert.deepEqual(s.commands, [{ op: 'link', keys: [SCOPE], args: { from: 'n2', to: 'n4', port: 1 } }]);
  assert.equal(s.visual.bends.size, 0, 'no reroute point is required for the branch');
});
