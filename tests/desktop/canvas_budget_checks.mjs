// SPDX-License-Identifier: AGPL-3.0-only
// TEST-ONLY browser benchmark for the large-canvas render budget.
// 仅测试：真实 Chromium 大图渲染预算与拖动观察基准，不作验收判定。
//
// Runs inside the existing software-Chrome controlled runner on the existing
// synthetic host: no devices, no engine, no audio, no external network and no
// npm install. The production canvasBoard/canvasFrames modules run in the
// real page DOM - never the Node DOM shim - on the production-legal 8x8
// synthetic scenes from tests/canvas-budget-browser-scene.mjs (4/8/16 send
// racks of four processors and twelve notes; 64/128/256 cards).
//
// Wall times and next-animation-frame waits are observational only: this
// entry reports them and never gates on a timing or fps threshold. The
// deterministic functional invariants stay strict: skipped no-change renders perform zero
// layout reads and zero path writes with byte-identical paths, every applied
// path equals a brute-force recomputation, each geometry trigger remeasures,
// unusable input fails open and recovers, the trusted pointer drag applies
// its exact intended motion, paths outside the dragged card stay identical,
// no host mix/start/record traffic is posted, and no pointer capture or
// animation frame leaks.
//
// This entry measures the candidate checkout only. A baseline would need a
// second checkout of the pre-budget renderer, which this entry never creates,
// so these numbers are explicitly not a speedup comparison. The Node
// old-to-new comparison stays in tests/canvas-render-budget.bench.mjs and the
// recorded table in docs/canvas-verification.md.
//
// The drag runs with navigation guides disabled so the intended-motion
// assertions are exact; guide snapping itself is covered by the Node canvas
// gesture tests and the browser gesture checks, not by this benchmark.
import assert from 'node:assert/strict';
import { catalog } from '../../packages/routes/workflow.mjs';
import { budgetScene, validateBudgetScene } from '../canvas-budget-browser-scene.mjs';

const SIZES = [4, 8, 16];
const RENDERS = 10;
const MOVES = 20;
const STEP_X = 8;
const STEP_Y = 3;
const SETTLE_MS = 300;
const FORBIDDEN_ACTIONS = ['mix', 'start', 'stop', 'record', 'startRecord', 'stopRecord'];

const median = values => {
  const sorted = [...values].sort((a, b) => a - b);
  const middle = Math.floor(sorted.length / 2);
  return sorted.length % 2 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
};
const rowKey = row => row.scope + '|' + row.from + '|' + row.to + '|' + row.port;

// ---- in-page phases (serialized by Playwright; no closures allowed) -------

// Context comes from the launch environment only: the controlled runner's
// software flags plus the page's own user agent, core count, device pixel
// ratio and build marker. No WebGL context is probed, so this benchmark
// never asks the GPU for a renderer string.
async function benchContext() {
  const build = document.querySelector('meta[name="fw-build"]');
  return {
    userAgent: navigator.userAgent,
    hardwareConcurrency: navigator.hardwareConcurrency,
    devicePixelRatio: window.devicePixelRatio,
    reducedMotion: matchMedia('(prefers-reduced-motion: reduce)').matches,
    commit: build?.dataset?.commit ?? 'unknown'
  };
}

async function benchMount(payload) {
  window.__fwBudgetInstrument = (() => {
    const counts = { offsetReads: 0, rectReads: 0, dWrites: 0 };
    const rafPending = new Set();
    const saved = [];
    let installed = false;
    return {
      counts, rafPending,
      install() {
        if (installed) return;
        installed = true;
        const html = HTMLElement.prototype;
        for (const name of ['offsetLeft', 'offsetTop', 'offsetWidth', 'offsetHeight']) {
          const desc = Object.getOwnPropertyDescriptor(html, name);
          saved.push(() => Object.defineProperty(html, name, desc));
          Object.defineProperty(html, name, {
            configurable: true, enumerable: desc.enumerable,
            get() { counts.offsetReads++; return desc.get.call(this); }
          });
        }
        const element = Element.prototype;
        const gbcr = Object.getOwnPropertyDescriptor(element, 'getBoundingClientRect');
        saved.push(() => Object.defineProperty(element, 'getBoundingClientRect', gbcr));
        Object.defineProperty(element, 'getBoundingClientRect', {
          configurable: true, enumerable: gbcr.enumerable,
          value(...args) { counts.rectReads++; return gbcr.value.apply(this, args); }
        });
        const setter = Object.getOwnPropertyDescriptor(element, 'setAttribute');
        saved.push(() => Object.defineProperty(element, 'setAttribute', setter));
        Object.defineProperty(element, 'setAttribute', {
          configurable: true, enumerable: setter.enumerable,
          value(name, value) {
            if (name === 'd') counts.dWrites++;
            return setter.value.call(this, name, value);
          }
        });
        const raf = window.requestAnimationFrame.bind(window);
        const caf = window.cancelAnimationFrame.bind(window);
        saved.push(() => { window.requestAnimationFrame = raf; window.cancelAnimationFrame = caf; });
        window.requestAnimationFrame = callback => {
          const id = raf(time => { rafPending.delete(id); callback(time); });
          rafPending.add(id);
          return id;
        };
        window.cancelAnimationFrame = id => { rafPending.delete(id); caf(id); };
      },
      restore() {
        if (!installed) return;
        installed = false;
        while (saved.length) saved.pop()();
        rafPending.clear();
        counts.offsetReads = counts.rectReads = counts.dWrites = 0;
      },
      reset() { counts.offsetReads = counts.rectReads = counts.dWrites = 0; }
    };
  })();
  const t0 = performance.now();
  const { canvasBoard } = await import('/apps/studio/canvas-board.mjs');
  const { canvasFrames, canvasLayout } = await import('/apps/studio/canvas-frames.mjs');
  const { appearance } = await import('/apps/studio/canvas-wires.mjs');
  const { width, height } = payload;
  const root = document.createElement('section');
  root.id = 'fw-budget-bench';
  root.className = 'graph-surface graph-workspace';
  root.style.cssText = 'position:fixed;left:0;top:0;width:1280px;height:800px;z-index:2147483000';
  // Register the bench before the first DOM insertion or module call: a mount
  // that throws midway must still leave cleanup a handle on the root and on
  // every module allocated so far, so a failed mount leaks neither.
  const budget = { root, payload };
  window.__fwBudget = budget;
  const viewport = document.createElement('div');
  viewport.className = 'viewport';
  viewport.tabIndex = 0;
  const bounds = document.createElement('div');
  bounds.className = 'bounds';
  bounds.style.width = width + 'px';
  bounds.style.height = height + 'px';
  const board = document.createElement('div');
  board.className = 'board';
  board.style.width = width + 'px';
  board.style.height = height + 'px';
  const nodes = document.createElement('div');
  nodes.className = 'nodes';
  board.append(nodes);
  bounds.append(board);
  viewport.append(bounds);
  root.append(viewport);
  document.body.append(root);
  budget.viewport = viewport;
  budget.board = board;
  const handles = [];
  for (const item of payload.session) {
    const at = payload.locations[item.id];
    const el = document.createElement('div');
    el.className = 'node ' + (item.kind === 'input' ? 'src' : 'sink');
    el.dataset.node = item.id;
    el.style.left = at.x + 'px';
    el.style.top = at.y + 'px';
    el.style.width = at.w + 'px';
    el.style.height = at.h + 'px';
    const heading = document.createElement('span');
    heading.className = 'node-id';
    const copy = document.createElement('span');
    copy.className = 'node-copy';
    const strong = document.createElement('strong');
    strong.textContent = item.id;
    copy.append(strong);
    heading.append(copy);
    el.append(heading);
    nodes.append(el);
    handles.push({
      id: '@' + item.id, el, width: at.w, height: at.h,
      boundingRect: [at.x, at.y, at.w, at.h],
      update(nx, ny, nw, nh) {
        el.style.left = nx + 'px'; el.style.top = ny + 'px';
        el.style.width = nw + 'px'; el.style.height = nh + 'px';
      },
      move(dx, dy) { this.update(at.x + dx, at.y + dy, at.w, at.h); }
    });
  }
  const racks = new Map(Object.entries(payload.racks));
  const edge = scope => payload.edges.find(item => item.id === scope);
  const state = { flags: new Map(), bends: new Map(), edge: null };
  const visual = appearance(state, racks);
  const layout = canvasLayout('');
  budget.visual = visual;
  budget.layout = layout;
  const commands = [], actions = [];
  const view = canvasBoard({
    board, racks, edge, zh: false,
    command: (op, keys, args) => commands.push([op, keys, args]),
    title: scope => scope, state, inspect: () => {},
    // canvasBoard reads the session through session.nodes, the production
    // contract; the channel-handle loop above reads the array itself.
    session: { nodes: payload.session }, canPanel: false, visual, layout,
    beginBend: () => () => {}
  });
  budget.view = view;
  const frames = canvasFrames({
    viewport, board, zh: false, layout,
    recordLayout: () => {}, grow: () => {}, change: ids => view.redraw(ids),
    menu: () => {}, focus: () => {}, editable: () => true,
    action: (op, keys, args) => actions.push([op, keys, args]),
    selectionChanged: () => {}, zoom: () => {},
    navigation: { mode: 'drag', guides: false },
    onTemplate: () => {}, dialog: { close() {} },
    channelHandles: () => handles, channelPositions: new Map(),
    visual, reroutes: view.wires.reroutes
  });
  budget.frames = frames;
  budget.commands = commands;
  budget.actions = actions;
  frames.refresh();
  budget.snapshot = () => [...view.layer.querySelectorAll('.wire')].map(group => ({
    scope: group.dataset.scope, from: group.dataset.from, to: group.dataset.to,
    port: group.dataset.port,
    d: [...group.querySelectorAll('path')].map(path => path.getAttribute('d')),
    hidden: group.classList.contains('fx-lines-hidden'),
    display: group.style.display
  }));
  budget.dOnly = () => budget.snapshot().map(row => row.d.join('|'));
  return {
    mountMs: performance.now() - t0,
    cards: board.querySelectorAll('section.fx-card').length,
    viewCards: view.cards.size,
    wires: view.layer.querySelectorAll('.wire').length,
    channels: board.querySelectorAll('.node[data-node]').length,
    board: [board.offsetWidth, board.offsetHeight]
  };
}

async function benchPlace1() {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const { paths, locations, width, height } = budget.payload;
  instrument.install();
  instrument.reset();
  const t0 = performance.now();
  budget.view.place(paths, locations, width, height, width, height);
  const ms = performance.now() - t0;
  const counts = { ...instrument.counts };
  const wires = budget.snapshot().length;
  instrument.restore();
  // The app pipeline re-reads the board after every place(); sync the frames
  // once here so the drag below starts from the placed geometry.
  budget.frames.refresh();
  return { ms, counts, wires };
}

async function benchPlaceN({ renders }) {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const { paths, locations, width, height } = budget.payload;
  instrument.install();
  const before = budget.snapshot();
  instrument.reset();
  const t0 = performance.now();
  for (let i = 0; i < renders; i++) budget.view.place(paths, locations, width, height, width, height);
  const ms = performance.now() - t0;
  const counts = { ...instrument.counts };
  const equal = JSON.stringify(budget.snapshot()) === JSON.stringify(before);
  instrument.restore();
  return { ms, counts, equal };
}

async function benchBrute() {
  const budget = window.__fwBudget;
  const { wirePath } = await import('/apps/studio/canvas-knots.mjs');
  const instrument = window.__fwBudgetInstrument;
  instrument.install();
  instrument.reset();
  const { view, visual } = budget;
  const expected = [];
  for (const group of view.layer.querySelectorAll('.wire')) {
    const { scope, from, to } = group.dataset;
    const port = Number(group.dataset.port);
    const knots = visual.bends.get(visual.wire(scope, { from, to, port })) || [];
    const a = view.anchor(scope, from, true, 0);
    const b = view.anchor(scope, to, false, port);
    expected.push({ scope, from, to, d: wirePath(a, b, knots) });
  }
  const reads = instrument.counts.offsetReads;
  const applied = [];
  for (const group of view.layer.querySelectorAll('.wire')) {
    applied.push({
      scope: group.dataset.scope, from: group.dataset.from, to: group.dataset.to,
      line: group.querySelector('.line').getAttribute('d'),
      under: group.querySelector('.under').getAttribute('d'),
      hit: group.querySelector('.hit').getAttribute('d')
    });
  }
  instrument.restore();
  return { reads, expected, applied };
}

async function benchDragPrep({ key, moves, stepX, stepY }) {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const card = budget.view.cards.get(key);
  const title = card.querySelector('.fx-title');
  // The production board can place the first lane outside the 1280x800
  // viewport, so scroll the real title into view exactly like the
  // production follow gate before measuring anything.
  title.scrollIntoView({ block: 'center', inline: 'center' });
  const viewportRect = budget.viewport.getBoundingClientRect();
  const titleRect = title.getBoundingClientRect();
  const boardScale = budget.board.getBoundingClientRect().width / budget.board.offsetWidth;
  // Safe title point: the title's own center; the hit test below proves it
  // lands on the real card title and is not occluded.
  const startX = Math.round(titleRect.left + titleRect.width / 2);
  const startY = Math.round(titleRect.top + titleRect.height / 2);
  const hit = document.elementFromPoint(startX, startY);
  const plan = {
    minX: startX, minY: startY,
    maxX: startX + stepX * moves, maxY: startY + stepY * moves
  };
  // The drag clamps card motion to the board, so the card's logical margins
  // must fit the whole planned trajectory while the board stays at scale 1.
  const clampSafe = boardScale === 1 &&
    card.offsetLeft + stepX * moves <= budget.payload.width &&
    card.offsetTop + stepY * moves <= budget.payload.height;
  instrument.install();
  instrument.reset();
  document.addEventListener('pointerdown', event => {
    budget.pointerId = event.pointerId;
  }, { capture: true, once: true });
  budget.card = card;
  const node = key.split('/')[1];
  // Serialized into the page, so this encoder is local and must stay
  // byte-identical to the driver's rowKey: scope|from|to|port, with the
  // dataset port string.
  const keyOf = row => row.scope + '|' + row.from + '|' + row.to + '|' + row.port;
  const target = budget.snapshot().filter(row =>
    row.scope === key.split('/')[0] && (row.from === node || row.to === node))
    .map(keyOf);
  return {
    startX, startY, key,
    left0: card.style.left, top0: card.style.top,
    rafBaseline: instrument.rafPending.size,
    before: budget.snapshot(), target,
    boardScale, clampSafe, plan,
    viewportRect: { left: viewportRect.left, top: viewportRect.top,
      right: viewportRect.right, bottom: viewportRect.bottom },
    titleRect: { left: titleRect.left, top: titleRect.top,
      right: titleRect.right, bottom: titleRect.bottom },
    hit: hit ? { tag: hit.tagName, className: hit.getAttribute('class') || '',
      inTitle: title.contains(hit), inCard: card.contains(hit) } : null
  };
}

async function benchDragSample() {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const t0 = performance.now();
  // Observational next-rAF wait: the drag move was queued on an earlier
  // animation frame callback, so this measures the time from this call to
  // the next animation-frame callback - not end-to-end frames per second.
  await new Promise(resolve => requestAnimationFrame(resolve));
  // Force layout after the move's writes without touching instrumented reads.
  void document.documentElement.clientHeight;
  return {
    ms: performance.now() - t0,
    offsetReads: instrument.counts.offsetReads,
    rectReads: instrument.counts.rectReads,
    dWrites: instrument.counts.dWrites,
    left: budget.card.style.left,
    top: budget.card.style.top
  };
}

async function benchDragPost() {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const card = budget.card;
  const title = card.querySelector('.fx-title');
  const result = {
    busy: budget.frames.busy(),
    captured: Boolean(budget.pointerId) &&
      (card.hasPointerCapture(budget.pointerId) || Boolean(title?.hasPointerCapture(budget.pointerId))),
    left: card.style.left,
    top: card.style.top,
    counts: { ...instrument.counts },
    rafPending: instrument.rafPending.size,
    after: budget.snapshot(),
    traffic: window.traffic.map(item => typeof item === 'string' ? item : item.action)
  };
  instrument.restore();
  return result;
}

async function benchAfterStray() {
  const budget = window.__fwBudget;
  return { left: budget.card.style.left, top: budget.card.style.top };
}

async function benchTriggerFlags({ key }) {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const { visual, view } = budget;
  const { paths, locations, width, height } = budget.payload;
  const place = () => budget.view.place(paths, locations, width, height, width, height);
  instrument.install();
  const out = {};
  try {
    // After the drag, an unchanged render must still skip and stay exact.
    instrument.reset();
    const settleStart = budget.snapshot();
    const settleDs = budget.dOnly();
    out.settleDs = settleDs;
    place();
    out.stableReads = instrument.counts.offsetReads;
    out.stableEqual = JSON.stringify(budget.snapshot()) === JSON.stringify(settleStart);
    // A flag change must remeasure and apply the hidden class.
    visual.toggle([key], 'lines');
    instrument.reset();
    place();
    out.flagReads = instrument.counts.offsetReads;
    out.flagDs = budget.dOnly();
    const group = [...view.layer.querySelectorAll('.wire')].find(item =>
      key.startsWith(item.dataset.scope + '/' + item.dataset.from) ||
      key.startsWith(item.dataset.scope + '/' + item.dataset.to));
    out.flagHidden = Boolean(group?.classList.contains('fx-lines-hidden'));
    // Toggle back: the class goes away, geometry returns and skips resume.
    visual.toggle([key], 'lines');
    instrument.reset();
    place();
    out.unflagReads = instrument.counts.offsetReads;
    out.unflagHidden = Boolean(group?.classList.contains('fx-lines-hidden'));
    instrument.reset();
    place();
    out.resumeReads = instrument.counts.offsetReads;
    out.finalEqual = JSON.stringify(budget.snapshot()) === JSON.stringify(settleStart)
      && JSON.stringify(budget.dOnly()) === JSON.stringify(settleDs);
  } finally {
    instrument.restore();
  }
  return out;
}

async function benchTriggerChannel({ channel }) {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const { paths, locations, width, height } = budget.payload;
  const place = () => budget.view.place(paths, locations, width, height, width, height);
  const box = locations[channel];
  const original = { x: box.x, y: box.y, w: box.w, h: box.h };
  instrument.install();
  const out = {};
  try {
    const before = budget.dOnly();
    const beforeRows = budget.snapshot();
    box.x += 40;
    instrument.reset();
    place();
    out.moveReads = instrument.counts.offsetReads;
    out.moveDs = budget.dOnly();
    out.beforeDs = before;
    out.changed = beforeRows
      .filter((row, index) => row.d.join('|') !== out.moveDs[index])
      .map(row => ({ scope: row.scope, from: row.from, to: row.to, port: row.port }));
    instrument.reset();
    place();
    out.idleReads = instrument.counts.offsetReads;
    out.idleStable = JSON.stringify(out.moveDs) === JSON.stringify(budget.dOnly());
    box.x = original.x;
    instrument.reset();
    place();
    out.restoreReads = instrument.counts.offsetReads;
    instrument.reset();
    place();
    out.resumeReads = instrument.counts.offsetReads;
    out.backToStart = JSON.stringify(before) === JSON.stringify(budget.dOnly());
  } finally {
    instrument.restore();
    box.x = original.x;
  }
  return out;
}

async function benchTriggerInvalid() {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const { visual } = budget;
  const { paths, locations, width, height } = budget.payload;
  const place = () => budget.view.place(paths, locations, width, height, width, height);
  instrument.install();
  const out = {};
  try {
    // A nested flag value is unusable: fail open, every pass remeasures.
    visual.flags.set('bench/invalid', { nested: {} });
    instrument.reset(); place();
    out.firstReads = instrument.counts.offsetReads;
    instrument.reset(); place();
    out.repeatReads = instrument.counts.offsetReads;
    // Recovery: the next valid geometry remeasures, then skips resume.
    visual.flags.delete('bench/invalid');
    instrument.reset(); place();
    out.recoveryReads = instrument.counts.offsetReads;
    instrument.reset(); place();
    out.resumeReads = instrument.counts.offsetReads;
  } finally {
    visual.flags.delete('bench/invalid');
    instrument.restore();
  }
  return out;
}

async function benchCleanup() {
  const budget = window.__fwBudget;
  const instrument = window.__fwBudgetInstrument;
  const out = { disposed: false };
  try {
    // The instrumentation comes off first, under its own guard, so a failing
    // dispose below can never leave the prototype wrappers installed. It is
    // restored even when the mount threw before any module was allocated.
    try { instrument?.restore(); } catch { out.restoreFailed = true; }
    if (budget) {
      // Dispose each allocated module independently: one failing dispose
      // must not skip the other or the root removal below.
      try { budget.frames?.dispose(); } catch { out.disposeFailed = true; }
      try { budget.view?.wires?.dispose(); } catch { out.disposeFailed = true; }
      out.disposed = Boolean(budget.frames) && Boolean(budget.view);
    }
  } finally {
    // Remove the exact bench root even when the mount threw before the view
    // or frames existed, then drop the global handles unconditionally.
    try { budget?.root?.remove(); } catch { out.removeFailed = true; }
    document.getElementById('fw-budget-bench')?.remove();
    delete window.__fwBudget;
    delete window.__fwBudgetInstrument;
  }
  out.leftover = document.querySelectorAll('#fw-budget-bench').length;
  out.instrumentLeft = Boolean(window.__fwBudgetInstrument);
  return out;
}

// ---- Node driver -----------------------------------------------------------

const isDsp = node => Object.hasOwn(catalog, node.kind) && node.kind !== 'note';

function targetOf(scene) {
  const scope = scene.sends[0];
  const graph = scene.racks.get(scope);
  const byId = new Map(graph.nodes.map(item => [item.id, item]));
  // A middle real DSP: exactly one input and one output cable, both ending
  // at other catalog processors. The literal src/out terminals and notes
  // never qualify, so the drag target is always a real fx card.
  const node = graph.nodes.find(item => {
    if (!isDsp(item)) return false;
    const up = graph.links.filter(link => link.to === item.id);
    const down = graph.links.filter(link => link.from === item.id);
    return up.length === 1 && down.length === 1 &&
      isDsp(byId.get(up[0].from)) && isDsp(byId.get(down[0].to));
  });
  assert.ok(node, 'the bench needs a middle real DSP card with exactly two cables');
  return { scope, node: node.id, key: scope + '/' + node.id };
}

// Pure fixture validation, run in Node before any serialization: the page
// functions only receive the payload, so every structural assumption they
// rely on is proven here. Returns the drag target, the channel-move trigger
// and the exact source-anchored rows a channel move must affect.
export function fixtureFacts(scene) {
  assert.ok(Array.isArray(scene.session) && scene.session.length > 0,
    'the session adapter wraps a non-empty session array');
  const ids = new Set();
  for (const item of scene.session) {
    assert.ok(typeof item.id === 'string' && item.id.length > 0, 'session ids exist');
    assert.ok(item.kind === 'input' || item.kind === 'bus', 'session kinds are channels');
    assert.ok(!ids.has(item.id), 'session ids are unique');
    ids.add(item.id);
    const at = scene.locations[item.id];
    assert.ok(at && [at.x, at.y, at.w, at.h].every(Number.isFinite),
      'every session channel has a finite location box');
  }
  const target = targetOf(scene);
  const graph = scene.racks.get(target.scope);
  assert.ok(isDsp(graph.nodes.find(item => item.id === target.node)),
    'the target is a catalog processor card');
  // The channel-move trigger: the source channel of the first send.
  const channel = scene.mix.edges.find(item => item.id === scene.sends[0]).sourceNode;
  // Every send path anchored at that channel owns one source-anchored row.
  const anchored = scene.paths.filter(path => path.sourceNode === channel);
  assert.ok(anchored.length > 0, 'the channel anchors at least one send');
  const firstCard = scope => {
    const card = scene.racks.get(scope).nodes.find(isDsp);
    assert.ok(card, 'every rack owns a processor card');
    return card.id;
  };
  const expectedRows = anchored.map(path =>
    ({ scope: path.id, from: 'src', to: firstCard(path.id), port: '0' }));
  return { target, channel, expectedRows };
}

function assertBrute(brute, wires) {
  assert.ok(brute.reads > 0, 'brute force must read layout');
  assert.equal(brute.applied.length, wires);
  assert.equal(brute.expected.length, wires);
  brute.applied.forEach((row, index) => {
    const label = row.scope + ' ' + row.from + '->' + row.to;
    assert.equal(row.line, brute.expected[index].d, label + ' line');
    assert.equal(row.scope, brute.expected[index].scope, label + ' scope');
    assert.equal(row.from, brute.expected[index].from, label + ' from');
    assert.equal(row.to, brute.expected[index].to, label + ' to');
    assert.equal(row.under, row.line, label + ' under alignment');
    assert.equal(row.hit, row.line, label + ' hit alignment');
  });
}

export async function canvasBudgetChecks(page) {
  const software = Boolean(process.env.FW_BROWSER_SOFTWARE);
  const context = await page.evaluate(benchContext);
  const trafficBefore = await page.evaluate(() => window.traffic.length);
  console.log('Canvas render budget (browser, TEST-ONLY, observational; candidate only - not a speedup)');
  console.log('context: ' + context.userAgent + ' · cpus=' + context.hardwareConcurrency +
    ' · dpr=' + context.devicePixelRatio +
    ' · software=' + (software ? 'on' : 'off') + ' · reducedMotion=' + context.reducedMotion +
    ' · build=' + context.commit);
  for (const size of SIZES) {
    const scene = budgetScene(size);
    const validated = validateBudgetScene(scene);
    const facts = fixtureFacts(scene);
    const target = facts.target;
    const payload = {
      racks: Object.fromEntries(scene.racks),
      edges: scene.mix.edges.map(item => ({ id: item.id, sourceNode: item.sourceNode,
        destinationNode: item.destinationNode, enabled: item.enabled })),
      session: scene.session, paths: scene.paths, locations: scene.locations,
      width: scene.width, height: scene.height
    };
    try {
      const mount = await page.evaluate(benchMount, payload);
      assert.equal(mount.viewCards, size * 16, 'view card count');
      assert.equal(mount.cards, size * 16, 'real card count');
      assert.equal(mount.wires, size * 5, 'real wire count');
      assert.equal(mount.channels, 16, 'channel count');
      assert.equal(mount.board[0], payload.width);
      assert.equal(mount.board[1], payload.height);

      const place1 = await page.evaluate(benchPlace1);
      assert.ok(place1.counts.offsetReads > 0, 'first place must remeasure');
      assert.ok(place1.counts.dWrites > 0, 'first place must write every path');
      assert.equal(place1.wires, size * 5);

      const placeN = await page.evaluate(benchPlaceN, { renders: RENDERS });
      assert.equal(placeN.counts.offsetReads, 0, 'skipped renders must not read layout');
      assert.equal(placeN.counts.rectReads, 0, 'skipped renders must not read rects');
      assert.equal(placeN.counts.dWrites, 0, 'skipped renders must not write paths');
      assert.ok(placeN.equal, 'skipped renders must keep applied paths');

      assertBrute(await page.evaluate(benchBrute), size * 5);

      const prep = await page.evaluate(benchDragPrep,
        { key: target.key, moves: MOVES, stepX: STEP_X, stepY: STEP_Y });
      // The prep scrolls the real title into view. The hit must be that
      // card's title, the board must stay at scale 1, the card must have
      // logical room for the drag, and the whole planned trajectory - not
      // just its start - must stay 50px inside every actual viewport edge.
      const diag = `point=${prep.startX},${prep.startY} title=${JSON.stringify(prep.titleRect)} ` +
        `viewport=${JSON.stringify(prep.viewportRect)} hit=${JSON.stringify(prep.hit)} ` +
        `plan=${JSON.stringify(prep.plan)} boardScale=${prep.boardScale} clampSafe=${prep.clampSafe}`;
      assert.equal(prep.boardScale, 1, 'the board must stay at scale 1 - ' + diag);
      assert.ok(prep.clampSafe, 'the card has logical room for the whole trajectory - ' + diag);
      assert.ok(prep.hit && prep.hit.inTitle && prep.hit.inCard,
        'the drag point hits the real card title - ' + diag);
      assert.ok(prep.plan.minX >= prep.viewportRect.left + 50 &&
        prep.plan.maxX <= prep.viewportRect.right - 50 &&
        prep.plan.minY >= prep.viewportRect.top + 50 &&
        prep.plan.maxY <= prep.viewportRect.bottom - 50,
        'the whole 20-move trajectory stays away from the edge-pan zone - ' + diag);
      assert.equal(prep.target.length, 2, 'a mid-chain card owns two cables');
      await page.mouse.move(prep.startX, prep.startY);
      await page.mouse.down();
      const samples = [];
      for (let i = 0; i < MOVES; i++) {
        await page.mouse.move(prep.startX + STEP_X * (i + 1), prep.startY + STEP_Y * (i + 1));
        samples.push(await page.evaluate(benchDragSample));
      }
      await page.mouse.up();
      await page.waitForTimeout(SETTLE_MS);
      const post = await page.evaluate(benchDragPost);
      const left0 = parseInt(prep.left0, 10);
      const top0 = parseInt(prep.top0, 10);
      assert.equal(samples.length, MOVES);
      samples.forEach((sample, index) => {
        assert.equal(sample.left, `${left0 + STEP_X * (index + 1)}px`,
          'move ' + (index + 1) + ' applies the intended horizontal delta');
        assert.equal(sample.top, `${top0 + STEP_Y * (index + 1)}px`,
          'move ' + (index + 1) + ' applies the intended vertical delta');
      });
      assert.equal(post.left, `${left0 + STEP_X * MOVES}px`);
      assert.equal(post.top, `${top0 + STEP_Y * MOVES}px`);
      assert.ok(post.counts.dWrites > 0, 'the drag must rewrite the affected cables');
      assert.equal(post.busy, false, 'the drag must finish');
      assert.equal(post.captured, false, 'no leaked pointer capture');
      assert.equal(post.rafPending, prep.rafBaseline, 'no leaked animation frames');
      assert.deepEqual(post.traffic.filter(item => FORBIDDEN_ACTIONS.includes(item)), [],
        'no host mix/start/record traffic');
      const trafficAfter = await page.evaluate(() => window.traffic.length);
      assert.equal(trafficAfter, trafficBefore, 'the benchmark posts nothing to the host');
      const affected = new Set(prep.target);
      assert.equal(post.after.length, prep.before.length);
      let changed = 0;
      post.after.forEach((row, index) => {
        const previous = prep.before[index];
        assert.equal(rowKey(row), rowKey(previous), 'wire order is stable');
        assert.equal(new Set(row.d).size, 1, 'every path of one cable agrees');
        if (affected.has(rowKey(row))) {
          assert.notDeepEqual(row.d, previous.d, 'the dragged cables moved');
          changed++;
        } else {
          assert.deepEqual(row, previous, 'unaffected cables are untouched');
        }
      });
      assert.equal(changed, 2, 'exactly the dragged card cables changed');
      await page.mouse.move(prep.startX + STEP_X, prep.startY + STEP_Y);
      await page.mouse.up();
      const stray = await page.evaluate(benchAfterStray);
      assert.equal(stray.left, post.left, 'a stray move cannot restart the drag');
      assert.equal(stray.top, post.top);

      const flags = await page.evaluate(benchTriggerFlags, { key: target.key });
      assert.equal(flags.stableReads, 0, 'an unchanged render after the drag still skips');
      assert.ok(flags.stableEqual);
      assert.ok(flags.flagReads > 0, 'a flag change must remeasure');
      assert.deepEqual(flags.flagDs, flags.settleDs, 'a flag change must not move geometry');
      assert.ok(flags.flagHidden, 'the hidden class applies');
      assert.ok(flags.unflagReads > 0, 'restoring the flag must remeasure');
      assert.ok(!flags.unflagHidden);
      assert.equal(flags.resumeReads, 0, 'skips must resume after recovery');
      assert.ok(flags.finalEqual);

      const channel = await page.evaluate(benchTriggerChannel, { channel: facts.channel });
      assert.ok(channel.moveReads > 0, 'a moved channel box must remeasure');
      // The scene sends the first channel to both A buses, so the move must
      // affect exactly its two source-anchored rows; every other row keeps a
      // byte-identical path (per-index d comparison) and the box is restored.
      const expectedKeys = facts.expectedRows.map(row => rowKey(row)).sort();
      assert.equal(channel.changed.length, expectedKeys.length,
        'exactly the source-anchored cables move');
      assert.deepEqual(channel.changed.map(row => rowKey(row)).sort(), expectedKeys,
        'the moved cables are exactly the channel-anchored rows');
      assert.equal(channel.beforeDs.length, channel.moveDs.length, 'wire rows are stable');
      const moved = [];
      channel.beforeDs.forEach((ds, index) => {
        if (ds !== channel.moveDs[index]) moved.push(index);
      });
      assert.equal(moved.length, channel.changed.length,
        'only the changed cables differ; all other rows are identical');
      assert.equal(channel.idleReads, 0);
      assert.ok(channel.idleStable);
      assert.ok(channel.restoreReads > 0, 'restoring the box must remeasure');
      assert.equal(channel.resumeReads, 0);
      assert.ok(channel.backToStart, 'restored geometry reproduces the original paths');

      const invalid = await page.evaluate(benchTriggerInvalid);
      assert.ok(invalid.firstReads > 0, 'unusable flags fail open');
      assert.ok(invalid.repeatReads > 0, 'consecutive unusable flags keep failing open');
      assert.ok(invalid.recoveryReads > 0, 'valid geometry after invalid input remeasures');
      assert.equal(invalid.resumeReads, 0, 'skips resume after recovery');
      assertBrute(await page.evaluate(benchBrute), size * 5);

      const cleanup = await page.evaluate(benchCleanup);
      assert.ok(cleanup.disposed);
      assert.ok(!cleanup.restoreFailed && !cleanup.disposeFailed,
        'cleanup restores the instrumentation and disposes the bench');
      assert.equal(cleanup.leftover, 0);
      assert.equal(cleanup.instrumentLeft, false);

      const nextFrameMs = samples.map(sample => sample.ms);
      // Every sample carries cumulative counters, so each per-move value is
      // the delta against an independent preceding dWrites and offsetReads
      // counter; both must be nonnegative.
      const dPerMove = [];
      const readsPerMove = [];
      let previousD = 0;
      let previousReads = 0;
      for (const sample of samples) {
        const dDelta = sample.dWrites - previousD;
        const readsDelta = sample.offsetReads - previousReads;
        assert.ok(dDelta >= 0 && readsDelta >= 0, 'cumulative drag counters never decrease');
        dPerMove.push(dDelta);
        readsPerMove.push(readsDelta);
        previousD = sample.dWrites;
        previousReads = sample.offsetReads;
      }
      console.log(`scene racks=${size} cards=${size * 16} wires=${size * 5} channels=16 ` +
        `board=${payload.width}x${payload.height} processors=${validated.processors} delays=${validated.delays}`);
      console.log(` mount ms=${mount.mountMs.toFixed(1)} (element creation, observational)`);
      console.log(` place1 offsetReads=${place1.counts.offsetReads} rectReads=${place1.counts.rectReads} ` +
        `dWrites=${place1.counts.dWrites} ms=${place1.ms.toFixed(1)}`);
      console.log(` placeN renders=${RENDERS} offsetReads=${placeN.counts.offsetReads} ` +
        `rectReads=${placeN.counts.rectReads} dWrites=${placeN.counts.dWrites} pathsEqual=${placeN.equal} ` +
        `ms/render=${(placeN.ms / RENDERS).toFixed(2)}`);
      console.log(` drag moves=${MOVES} applied=${MOVES} next-rAF wait count=${nextFrameMs.length} ` +
        `median=${median(nextFrameMs).toFixed(2)}ms range=${Math.min(...nextFrameMs).toFixed(2)}-${Math.max(...nextFrameMs).toFixed(2)}ms ` +
        `(time from sample call to the next animation-frame callback; observational, not end-to-end FPS) ` +
        `dWrites/move median=${median(dPerMove)} offsetReads/move median=${median(readsPerMove)}`);
      console.log(` drag recovered busy=false capture=false raf=${post.rafPending}/${prep.rafBaseline} ` +
        `card=${post.left},${post.top} strayIgnored=true affectedRows=${changed}/2 othersIdentical=true`);
      console.log(` trigger stableReads=${flags.stableReads} flags>${flags.flagReads} hidden+restore ok ` +
        `channelReads=${channel.moveReads} idleStable ok restore ok ` +
        `invalidFailOpen=${invalid.firstReads}/${invalid.repeatReads} recovery=${invalid.recoveryReads} ` +
        `stable=${invalid.resumeReads} bruteEqual ok`);
    } finally {
      // Best-effort teardown: a cleanup that cannot run must not replace the
      // stage error with a second failure.
      try { await page.evaluate(benchCleanup); }
      catch (error) { console.warn('canvas budget cleanup failed: ' + error.message); }
    }
  }
  console.log('Browser benchmark completed. Observational timings on one headless software-rendered ' +
    'machine; no timing, fps, DPI, GPU or audio acceptance claim. Node old-to-new comparison: ' +
    'node tests/canvas-render-budget.bench.mjs.');
}
