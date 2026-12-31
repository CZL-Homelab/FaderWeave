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
// same press into a branch drag from the wire source. The input socket
// seeks a new source (dragFromRerouteToOutput), and the output branches.
// Reroute drags reuse the
// shared edge pan curve. These Node tests drive the real canvas-wires and
// canvas-cables entry points through a minimal synthetic DOM; the browser
// gesture checks remain the full visual acceptance path.
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasCables } from '../apps/studio/canvas-cables.mjs';
import { appearance, canvasWires, knotGesture } from '../apps/studio/canvas-wires.mjs';
import { beginVisual, restoreVisual } from '../apps/studio/canvas-journal.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { canvasModel } from '../apps/studio/canvas-model.mjs';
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
function fixture() {
  const graph = emptyGraph();
  graph.links = [];
  for (const kind of ['gain', 'highpass', 'delay', 'mix']) graph.nodes.push(createNode(graph, kind, 100, 100));
  for (const link of [
    { from: 'src', to: 'n1', port: 0 }, { from: 'n1', to: 'n2', port: 0 },
    { from: 'n2', to: 'n3', port: 0 }, { from: 'n3', to: 'out', port: 0 },
    { from: 'n2', to: 'n4', port: 0 }
  ]) graph.links.push(link);
  return graph;
}
function scene({graph=fixture(),workspace={},editable=()=>true}={}) {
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

  const visual = appearance(workspace, racks);
  const layout = { restore: rows => restored.push(rows) };
  const restored = [];
  const records = [];
  const beginBend = () => {
    const end = beginVisual(layout, [visual.bends]);
    return () => end((l, before, after) => records.push({ before, after }));
  };
  const wires = canvasWires({ board, layer, anchor, visual, links, beginBend });
  const commands = [], errors = [], searches = [], fans = [], grabs = [];
  const cables = canvasCables({
    board, view: { layer, anchor, wires }, racks,
    edge: () => ({ sourceNode: 'm:mic', destinationNode: 'm:player' }),
    editable,
    command: (op, keys, args = {}, grab) => { commands.push({ op, keys, args }); grabs.push(grab); },
    error: () => errors.push(true),
    search: (e, scope, args) => searches.push({ scope, args }),
    previewFan: (e, origin, replacement, targets) => fans.push({ from: origin?.id, replacement, targets })
  });
  const row = from => links.find(r => r.link.from === from).group;
  const knot = (group, index = 0) =>
    group.querySelector('.fx-knot[data-index="' + index + '"]');
  const dragFrom = (el, props) => {
    fire(el, 'pointerdown', { button: 0, ...props });
    fire(el, 'pointermove', { clientX: (props?.clientX ?? 0) + 40, clientY: (props?.clientY ?? 0) + 20, ...props });
  };
  return { graph, racks, viewport, board, layer, links, ports, anchor, visual, layout,workspace,grabs,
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
  assert.equal(knotGesture({knot:true,part:'input',shiftKey:true}), 'source');
  assert.equal(knotGesture({knot:true,part:'output'}), 'branch');
});

const hasGhost = s => s.layer.children.some(c => c.classList.contains('fx-ghost'));

test('a port drag previews one cable starting at four CSS pixels', () => {
  const s = scene(), output = s.ports.get('n2:out');
  doc.pointTarget = s.ports.get('n4:b');
  fire(output, 'pointerdown', { clientX: 380, clientY: 200 });
  assert.equal(hasGhost(s), false);
  fire(output, 'pointermove', { clientX: 383, clientY: 200 });
  assert.equal(hasGhost(s), false);
  fire(output, 'pointermove', { clientX: 384, clientY: 200 });
  assert.ok(s.layer.querySelector('.fx-ghost')?.getAttribute('d'));
  fire(output, 'pointermove', { clientX: 700, clientY: 222 });
  assert.equal(s.layer.querySelectorAll('.fx-ghost').length, 1);
  fire(output, 'pointercancel');
  assert.equal(hasGhost(s), false);
  assert.equal(s.cables.busy(), false);
  assert.equal(s.commands.length, 0);
});

test('losing primary cancels port and Shift branch previews without dropping the cable', () => {
  const s = scene(), group = s.row('n2'), output = s.ports.get('n2:out');
  s.wires.bend(group, { clientX: 300, clientY: 260 });
  for (const branch of [false, true]) {
    const handle = branch ? group : output;
    doc.pointTarget = s.board;
    fire(branch ? s.knot(group) : output, 'pointerdown', { clientX: 300, clientY: 260, shiftKey: branch, buttons: 1 });
    fire(handle, 'pointermove', { clientX: 1180, clientY: 400, buttons: 3 });
    fire(handle, 'pointermove', { pointerId: 8, buttons: 0 });
    assert.equal(hasGhost(s), true);
    assert.equal(rafCbs.size, 1);
    doc.pointTarget = branch ? s.board : s.ports.get('n4:b');
    fire(handle, 'pointermove', { clientX: 700, clientY: 400, button: branch ? -1 : 0, buttons: branch ? 0 : 2 });
    assert.equal(s.cables.busy(), false);
    assert.equal(handle.hasPointerCapture(7), false);
    assert.equal(hasGhost(s), false);
    assert.equal(rafCbs.size, 0);
    assert.equal(s.board.classList.contains('fx-wiring'), false);
    assert.equal(s.board.querySelectorAll('.fx-armed,.fx-legal,.fx-target').length, 0);
    fire(handle, 'pointerup', { clientX: 700, clientY: 400, button: branch ? 0 : 2, buttons: 0 });
  }
  assert.equal(s.commands.length + s.searches.length + s.fans.length + s.errors.length, 0);
});

test('neither a missed second tap nor a secondary release connects ports', () => {
  const s = scene(), output = s.ports.get('n2:out'), input = s.ports.get('n4:b');
  doc.pointTarget = input;
  fire(output, 'pointerdown');
  fire(output, 'pointerup');
  fire(input, 'pointerdown');
  fire(input, 'pointermove', { clientX: 1, button: -1, buttons: 0 });
  assert.equal(s.cables.busy(), false);
  fire(input, 'pointerup');
  fire(output, 'pointerdown');
  fire(output, 'pointerup', { clientX: 70, button: 2, buttons: 0 });
  assert.equal(s.cables.busy(), false);
  assert.equal(s.commands.length, 0);
});

test('clicking two ports highlights legal targets and connects without a drag preview', () => {
  const s = scene(), output = s.ports.get('n2:out'), input = s.ports.get('n4:b');
  fire(output, 'pointerdown');
  fire(output, 'pointerup', { clientX: 3 });
  assert.equal(hasGhost(s), false);
  assert.equal(output.classList.contains('fx-armed'), true);
  assert.equal(input.classList.contains('fx-legal'), true);
  assert.equal(s.ports.get('n1:a').classList.contains('fx-legal'), false);
  fire(input, 'pointerdown');
  assert.equal(hasGhost(s), false);
  fire(input, 'pointerup');
  assert.deepEqual(s.commands.map(({ op, args }) => [op, args.from, args.to, args.port]), [['link', 'n2', 'n4', 1]]);
  assert.equal(s.cables.busy(), false);
});

// LGraphCanvas.gesture.test.ts, slot click. A modified tap must not leave a
// half-finished click-to-connect operation behind, even after key release.
test('modified port taps never arm the next click', () => {
  const s = scene();
  for (const [id, key] of [['n2:out', 'ctrlKey'], ['n2:out', 'metaKey'], ['n3:a', 'shiftKey']]) {
    const port = s.ports.get(id);
    fire(port, 'pointerdown', { [key]: true });
    fire(port, 'pointerup', { clientX: 3 });
    assert.equal(s.cables.busy(), false, key);
    assert.equal(port.hasPointerCapture(7), false);
    assert.equal(s.board.classList.contains('fx-wiring'), false);
    assert.equal(s.board.querySelectorAll('.fx-armed').length, 0);
    assert.equal(s.board.querySelectorAll('.fx-legal').length, 0);
  }
  assert.equal(s.commands.length + s.errors.length + s.fans.length, 0);
});

test('a modified second port tap cancels a pending connection without changing the graph', () => {
  const s = scene(), output = s.ports.get('n2:out'), input = s.ports.get('n4:b');
  for (const key of ['shiftKey', 'ctrlKey', 'metaKey']) {
    fire(output, 'pointerdown');
    fire(output, 'pointerup');
    assert.equal(s.cables.busy(), true);
    fire(input, 'pointerdown', { [key]: true });
    fire(input, 'pointerup', { [key]: true });
    assert.equal(s.commands.length, 0, key);
    assert.equal(s.cables.busy(), false);
    assert.equal(s.errors.length, 0);
  }
  fire(output, 'pointerdown');
  fire(output, 'pointerup');
  fire(input, 'pointerdown');
  fire(input, 'pointerup');
  assert.deepEqual(s.commands.map(c => c.op), ['link']);
});

test('a far release without a pointermove can move a wired input or preview a fan', () => {
  const s = scene(), input = s.ports.get('n3:a'), output = s.ports.get('n2:out');
  doc.pointTarget = s.ports.get('n4:b');
  fire(input, 'pointerdown');
  assert.equal(hasGhost(s), false);
  fire(input, 'pointerup', { clientX: 40 });
  assert.deepEqual(s.commands.map(({ op, args }) => [op, args.oldTo, args.to, args.port]), [['move-link', 'n3', 'n4', 1]]);

  doc.pointTarget = s.ports.get('n1:out');
  fire(output, 'pointerdown', { shiftKey: true });
  assert.equal(hasGhost(s), false);
  fire(output, 'pointerup', { clientX: 40 });
  assert.deepEqual(s.fans.map(f => [f.from, f.replacement, f.targets.length]), [['n2', 'n1', 2]]);
  assert.equal(s.commands.length, 1);
});

function socketDrag(s,arc,side,target,index=0,end='pointerup') {
  const socket=arc.querySelectorAll('[data-socket="'+side+'"]')[index];
  doc.pointTarget=target;
  fire(socket,'pointerdown',{clientX:400,clientY:200});
  assert.equal(hasGhost(s),false);
  fire(socket,'pointermove',{clientX:520,clientY:310});
  fire(socket,end,{clientX:520,clientY:310});
  assert.equal(socket._captures.size,0);
  assert.equal(s.cables.busy(),false);
  assert.equal(hasGhost(s),false);
}

test('a socket drop carries only the relevant bends to the committed instance and port',()=>{
  for (const input of [true,false]) {
    const s=scene(),arc=s.row('n2');
    for (const x of [410,460,510]) s.wires.bend(arc,{clientX:x,clientY:200});
    const [key,knots]=[...s.visual.bends][0];
    socketDrag(s,arc,input?'input':'output',s.ports.get(input?'n1:out':'n4:b').closest('.fx-card'),1);
    const [{op,args}]=s.commands;
    assert.equal(op,input?'move-link':'link');
    assert.deepEqual(args,input?
      {from:'n1',to:'n3',port:0,oldFrom:'n2',oldTo:'n3',oldPort:0}:
      {from:'n2',to:'n4',port:1});
    const graph=editCanvas(s.graph,op,[],args);
    const current=scene({graph,workspace:s.workspace});
    const newKey=current.visual.wire(SCOPE,args);
    const end=beginVisual(current.layout,[current.visual.bends]);
    current.wires.inherit(s.grabs[0],SCOPE,args.to,args.port);
    const bends=current.visual.bends;
    if (input) assert.deepEqual(bends.get(newKey),knots.slice(1));
    else {
      const branch=bends.get(newKey);
      assert.deepEqual(branch.map(({x,y})=>({x,y})),knots.slice(0,2));
      assert.deepEqual(bends.get(key).slice(0,2),branch);
      assert.ok(branch.every(p=>p.shared));
      assert.notEqual(branch[0].shared,branch[1].shared);
      assert.deepEqual(bends.get(key)[2],knots[2]);
    }
    assert.equal(bends.has(key),!input);
    assert.equal(bends.has(current.visual.wire(SCOPE,{...args,port:1-args.port})),false);
    end((layout,before,after,attach)=>{
      assert.equal(attach,true);
      restoreVisual(before);
      assert.deepEqual(bends,new Map([[key,knots]]));
      restoreVisual(after);
      assert.equal(bends.has(key),!input);
      assert.equal(bends.get(newKey).length,2);
    },true);
  }
});

test('socket drops reject stale and locked edits, feedback, foreign racks and cancelled gestures',()=>{
  let editable=true;
  const s=scene({editable:()=>editable}),arc=s.row('n2');
  s.wires.bend(arc,{clientX:410,clientY:200});
  const saved=structuredClone(s.visual.bends);
  for (const end of ['pointercancel','lostpointercapture']) {
    socketDrag(s,arc,'input',s.ports.get('n1:out'),0,end);
    socketDrag(s,arc,'output',s.ports.get('n4:b'),0,end);
  }
  socketDrag(s,arc,'output',s.ports.get('n1:a'));
  socketDrag(s,arc,'input',s.ports.get('n3:out'));
  socketDrag(s,arc,'input',s.ports.get('n4:b'));
  socketDrag(s,arc,'input',s.ports.get('n2:out'));
  socketDrag(s,arc,'output',s.ports.get('n3:a'));
  const card=s.ports.get('n4:b').closest('.fx-card');
  card.dataset.scope='other';
  socketDrag(s,arc,'output',s.ports.get('n4:b'));
  socketDrag(s,arc,'input',s.ports.get('n4:out'));
  editable=false;
  socketDrag(s,arc,'input',s.ports.get('n1:out'));
  assert.equal(s.commands.length,0);
  editable=true;
  socketDrag(s,arc,'input',s.ports.get('n1:out'));
  const [{op,keys,args}]=s.commands;
  const model={mix:{racks:{[SCOPE]:s.graph}}};
  let checked=false,applied=false;
  const lock=canvasModel({model,recorder:{allowed:()=>{ checked=true; return false; }},apply:()=>{ applied=true; }});
  assert.equal(lock.change(op,keys,args),false);
  assert.ok(checked && !applied);
  const stale=editCanvas(s.graph,'link',[],{from:'src',to:'n3'});
  assert.throws(()=>editCanvas(stale,op,[],args));
  assert.deepEqual(s.visual.bends,saved);
  assert.equal(s.records.length,1);
});

test('branching from a shared feed resolves the upstream processor, retaining the original feed',()=>{
  const graph=fixture();
  graph.feed={scope:'peer',from:'n2'};
  const s=scene({graph}),arc=s.row('src');
  s.racks.set('peer',fixture());
  const hardware=new El('div');
  hardware.dataset.node='m:mic';
  s.board.append(hardware);
  s.wires.bend(s.row('n2'),{clientX:450,clientY:200});
  socketDrag(s,s.row('n2'),'input',hardware);
  assert.equal(s.commands.length,0,'the shared src is not the raw input channel');
  s.wires.bend(arc,{clientX:120,clientY:200});
  const target=s.ports.get('n4:b');
  socketDrag(s,arc,'output',target);
  assert.equal(s.commands.length,0,'a same-named local node must not impersonate the feed');
  const card=target.closest('.fx-card');
  card.dataset.scope='peer';
  card.dataset.fxKey='peer/n4';
  socketDrag(s,arc,'output',target);
  assert.deepEqual(s.commands,[{op:'link',keys:['peer'],args:{from:'n2',to:'n4',port:1}}]);
  assert.deepEqual(graph.feed,{scope:'peer',from:'n2'});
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
  assert.equal(hasGhost(s), false);
  fire(group, 'pointermove', { clientX: 302, clientY: 262 });
  assert.equal(hasGhost(s), false);
  fire(group, 'pointermove', { clientX: 700, clientY: 400 });
  assert.equal(hasGhost(s), true, 'a preview ghost appears');
  fire(group, 'pointerup', { clientX: 700, clientY: 400 });
  assert.deepEqual(s.commands, [{ op: 'link', keys: [SCOPE], args: { from: 'n2', to: 'n4', port: 1 } }]);
  assert.equal(s.errors.length, 0);
  assert.equal(hasGhost(s), false, 'the ghost is removed');
  assert.equal(s.board.classList.contains('fx-wiring'), false);
  assert.equal(s.visual.bends.size, 1, 'the preview leaves the original bend untouched until commit');
  assert.equal(s.records.length, 1, 'the insert stays a separate, undoable visual edit');

  // The recorded plan passes the real edit layer: valid, acyclic, single input.
  const next = editCanvas(s.graph, 'link', [], s.commands[0].args);
  assert.equal(validateGraph(next), true);
  assert.ok(next.links.some(l => l.from === 'n2' && l.to === 'n4' && l.port === 1));
  assert.deepEqual(s.graph.links, s.racks.get(SCOPE).links, 'the scene graph itself is untouched');
  const current=scene({graph:next,workspace:s.workspace});
  current.wires.inherit(s.grabs[0],SCOPE,'n4',1);
  const branch=current.links.find(r=>r.link.to==='n4' && r.link.port===1).group;
  assert.ok(branch.querySelector('.fx-shared'));
  const knot=current.knot(branch);
  fire(knot,'pointerdown',{clientX:300,clientY:260});
  fire(knot,'pointerup',{clientX:320,clientY:280});
  assert.equal(current.knot(current.row('n2')).getAttribute('cx'),'320');
  assert.equal(current.records.length,1);
  assert.equal(current.records[0].before.changes.length,2);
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

  // Grab just below the center at (600,400), then drag to the right edge.
  fire(point, 'pointerdown', { button: 0, clientX: 600, clientY: 404 });
  fire(point, 'pointermove', { clientX: 1180, clientY: 400 });
  assert.equal(rafCbs.size, 1, 'one pending pan frame while the edge is held');
  assert.equal(runFrame(), true);
  assert.ok(s.viewport.scrollLeft > 0, 'the viewport scrolls toward the edge');
  const followed = s.visual.bends.get(s.wires.reroutes()[0].key)[0];
  assert.ok(followed.x > 1180, 'the point keeps following the held pointer');
  assert.equal(followed.x, Math.min(1200, Math.round(1180 + s.viewport.scrollLeft)));
  assert.equal(followed.y, 396, 'panning preserves the grab offset');
  fire(point, 'pointerup', { clientX: 1180, clientY: 400 });
  assert.equal(rafCbs.size, 0, 'release stops the pan');
  assert.equal(s.wires.busy(), false);

  // A small drift at the edge stays idle. Blur cancels an actual drag.
  const x = followed.x - s.viewport.scrollLeft;
  fire(point, 'pointerdown', { button: 0, clientX: x, clientY: 400 });
  fire(point, 'pointermove', { clientX: x + 3, clientY: 400 });
  assert.equal(rafCbs.size, 0, 'no edge pan before a drag');
  fire(point, 'pointermove', { clientX: x, clientY: 410 });
  assert.equal(rafCbs.size, 1);
  assert.equal(+point.getAttribute('cy'), 406);
  for (const fn of [...(win._listeners.get('blur') ?? [])]) fn({});
  assert.equal(s.wires.busy(), false);
  assert.equal(rafCbs.size, 0);
  assert.equal(+point.getAttribute('cy'), 396);
  assert.equal(s.records.length, 3, 'only the insertion and two completed drags');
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

test('Shift-drag shares only the bends before the grabbed cable segment', () => {
  for (const [x,count] of [[390,0],[440,1],[480,2],[530,3]]) {
    const s=scene(), arc=s.row('n2');
    for (const clientX of [410,460,510]) s.wires.bend(arc,{clientX,clientY:200});
    const hit=arc.querySelector('.hit');
    doc.pointTarget=s.ports.get('n4:b');
    fire(hit,'pointerdown',{button:0,shiftKey:true,clientX:x,clientY:200});
    fire(arc,'pointermove',{clientX:700,clientY:400});
    fire(arc,'pointerup',{clientX:700,clientY:400});
    const [{op,args}]=s.commands;
    assert.equal(op,'link');
    const graph=editCanvas(s.graph,op,[],args);
    const current=scene({graph,workspace:s.workspace});
    if (s.grabs[0]) current.wires.inherit(s.grabs[0],SCOPE,args.to,args.port);
    const bends=current.visual.bends.get(current.visual.wire(SCOPE,args)) || [];
    assert.deepEqual(bends.map(p=>p.x),[410,460,510].slice(0,count));
  }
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
  assert.ok(hasGhost(s), 'Shift on the segment itself previews immediately');
  fire(group, 'pointermove', { clientX: 700, clientY: 400 });
  fire(group, 'pointerup', { clientX: 700, clientY: 400 });
  assert.deepEqual(s.commands, [{ op: 'link', keys: [SCOPE], args: { from: 'n2', to: 'n4', port: 1 } }]);
  assert.equal(s.visual.bends.size, 0, 'no reroute point is required for the branch');
});
