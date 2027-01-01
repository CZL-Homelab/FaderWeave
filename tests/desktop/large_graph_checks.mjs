// SPDX-License-Identifier: AGPL-3.0-only
// TEST-ONLY real-browser measurement for the large-graph minimap path.
// 仅测试：在真实 Chromium 中测量大图缩放/平移时的 minimap 布局读取，不作验收判定。
//
// Mounts the production canvasBoard / canvasFrames / canvasMap / canvasCamera
// modules in the real page DOM on the production-legal 16-send-rack scene
// from tests/canvas-budget-browser-scene.mjs (256 cards + 16 channels = 272
// minimap items, 80 wires) - the size docs/canvas-verification.md already
// references - and drives real wheel-zoom and camera-pan gestures through
// the production camera, with the minimap update scheduled on rAF exactly
// as graph-tools' updateMap does. Layout reads are counted by wrapping
// Element.prototype.getBoundingClientRect and the HTMLElement offset*
// getters in the page, tagged by whether they happen inside map.update().
// Wall times are observational only and never gated; the strict assertions
// gate only on the layout-read count per gesture step (O(1), not O(cards))
// and on byte-identical minimap / wire / card geometry before and after.
//
// Synthetic data only: no devices, no engine, no audio, no network.
import assert from 'node:assert/strict';
import { budgetScene, validateBudgetScene } from '../canvas-budget-browser-scene.mjs';

const ZOOM_STEPS = 6;
const PAN_STEPS = 4;
const MAX_MAP_READS_PER_STEP = 20;
const MAX_MAP_OFFSET_READS_PER_STEP = 10;

const median = values => {
  const sorted = [...values].sort((a, b) => a - b);
  const middle = Math.floor(sorted.length / 2);
  return sorted.length % 2 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
};

// ---- in-page phases (serialized by Playwright; no closures allowed) -------

async function mountLargeGraph(payload) {
  window.__fwLargeInstrument = (() => {
    const counts = { mapRectReads: 0, otherRectReads: 0, mapOffsetReads: 0, otherOffsetReads: 0 };
    const saved = [];
    let installed = false;
    return {
      counts,
      install() {
        if (installed) return;
        installed = true;
        const html = HTMLElement.prototype;
        for (const name of ['offsetLeft', 'offsetTop', 'offsetWidth', 'offsetHeight']) {
          const desc = Object.getOwnPropertyDescriptor(html, name);
          saved.push(() => Object.defineProperty(html, name, desc));
          Object.defineProperty(html, name, {
            configurable: true, enumerable: desc.enumerable,
            get() { if (window.__fwInMap) counts.mapOffsetReads++; else counts.otherOffsetReads++; return desc.get.call(this); }
          });
        }
        const element = Element.prototype;
        const gbcr = Object.getOwnPropertyDescriptor(element, 'getBoundingClientRect');
        saved.push(() => Object.defineProperty(element, 'getBoundingClientRect', gbcr));
        Object.defineProperty(element, 'getBoundingClientRect', {
          configurable: true, enumerable: gbcr.enumerable,
          value(...args) {
            if (window.__fwInMap) counts.mapRectReads++; else counts.otherRectReads++;
            return gbcr.value.apply(this, args);
          }
        });
      },
      restore() {
        if (!installed) return;
        installed = false;
        while (saved.length) saved.pop()();
      },
      reset() { counts.mapRectReads = counts.otherRectReads = counts.mapOffsetReads = counts.otherOffsetReads = 0; }
    };
  })();
  const { canvasBoard } = await import('/apps/studio/canvas-board.mjs');
  const { canvasFrames, canvasLayout } = await import('/apps/studio/canvas-frames.mjs');
  const { appearance } = await import('/apps/studio/canvas-wires.mjs');
  const { canvasMap } = await import('/apps/studio/canvas-map.mjs');
  const { canvasCamera } = await import('/apps/studio/canvas-camera.mjs');
  const { width, height } = payload;
  const root = document.createElement('section');
  root.id = 'fw-large-graph';
  root.className = 'graph-surface graph-workspace';
  root.style.cssText = 'position:fixed;left:0;top:0;width:1280px;height:800px;z-index:2147483000';
  const budget = { root, payload };
  window.__fwLarge = budget;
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
  let map, camera;
  const commands = [], actions = [];
  const scheduleMap = () => {
    if (!map || budget.updateFrame) return;
    budget.updateFrame = requestAnimationFrame(() => { budget.updateFrame = null; map.update(); });
  };
  const view = canvasBoard({
    board, racks, edge, zh: false,
    command: (op, keys, args) => commands.push([op, keys, args]),
    title: scope => scope, state, inspect: () => {},
    session: { nodes: payload.session }, canPanel: false, visual, layout,
    beginBend: () => () => {}
  });
  budget.view = view;
  const frames = canvasFrames({
    viewport, board, zh: false, layout,
    recordLayout: () => {}, grow: () => {}, change: ids => { view.redraw(ids); scheduleMap(); },
    menu: () => {}, focus: () => {}, editable: () => true,
    action: (op, keys, args) => actions.push([op, keys, args]),
    selectionChanged: scheduleMap, zoom: () => {},
    navigation: { mode: 'drag', guides: false },
    onTemplate: () => {}, dialog: { close() {} },
    channelHandles: () => handles, channelPositions: new Map(),
    visual, reroutes: view.wires.reroutes
  });
  budget.frames = frames;
  budget.commands = commands;
  budget.actions = actions;
  map = canvasMap({ board, viewport, zh: false, prefs: {},
    navigate: (u, v, dy) => { if (!frames.busy()) camera.navigateMap(u, v, dy); } });
  budget.map = map;
  const origUpdate = map.update.bind(map);
  map.update = (...args) => {
    window.__fwInMap = true;
    try { return origUpdate(...args); } finally { window.__fwInMap = false; }
  };
  const camState = { camera: null };
  budget.camState = camState;
  camera = canvasCamera({ board, viewport, state: camState,
    navigation: { mode: 'drag', guides: false },
    changed: () => { frames.reproject(); scheduleMap(); } });
  budget.camera = camera;
  viewport.addEventListener('wheel', e => camera.scroll(e), { passive: false });
  budget.snapshotMap = () => [...root.querySelectorAll('.canvas-map-item,.canvas-map-group')].map(el =>
    [el.className, el.style.left, el.style.top, el.style.width, el.style.height].join('|')).join('\n');
  budget.wireDs = () => [...view.layer.querySelectorAll('.wire')].map(group =>
    [...group.querySelectorAll('path')].map(path => path.getAttribute('d')).join('|'));
  budget.cardPositions = () => [...board.querySelectorAll('.fx-card')].map(el => el.style.left + ',' + el.style.top);
  view.place(payload.paths, payload.locations, width, height, width, height);
  frames.refresh();
  camera.present(width, height, 1);
  map.update();
  await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)));
  return {
    cards: board.querySelectorAll('.fx-card').length,
    wires: view.layer.querySelectorAll('.wire').length,
    channels: board.querySelectorAll('.node[data-node]').length,
    mapItems: root.querySelectorAll('.canvas-map-item').length,
    mapGroups: root.querySelectorAll('.canvas-map-group').length,
    mapVisible: !root.querySelector('.canvas-map').hidden,
    scale: camState.camera?.scale ?? null
  };
}

async function measureSteps({ kind, steps }) {
  const budget = window.__fwLarge;
  const instrument = window.__fwLargeInstrument;
  const viewport = budget.viewport;
  const rect = viewport.getBoundingClientRect();
  const cx = Math.round(rect.left + rect.width / 2);
  const cy = Math.round(rect.top + rect.height / 2);
  instrument.install();
  const results = [];
  try {
    for (let i = 0; i < steps; i++) {
      instrument.reset();
      const before = budget.snapshotMap();
      const t0 = performance.now();
      if (kind === 'zoomIn') viewport.dispatchEvent(new WheelEvent('wheel',
        { bubbles: true, cancelable: true, deltaY: -120, clientX: cx, clientY: cy }));
      else if (kind === 'zoomOut') viewport.dispatchEvent(new WheelEvent('wheel',
        { bubbles: true, cancelable: true, deltaY: 120, clientX: cx, clientY: cy }));
      else if (kind === 'pan') budget.camera.panBy(40, 20);
      else if (kind === 'panBack') budget.camera.panBy(-40, -20);
      await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)));
      const after = budget.snapshotMap();
      const changedItems = before === after ? 0 :
        before.split('\n').filter((line, index) => line !== after.split('\n')[index]).length;
      results.push({
        kind, step: i + 1, ms: performance.now() - t0,
        scale: budget.camState.camera?.scale ?? null,
        tx: budget.camState.camera?.tx ?? null, ty: budget.camState.camera?.ty ?? null,
        mapRectReads: instrument.counts.mapRectReads,
        mapOffsetReads: instrument.counts.mapOffsetReads,
        otherRectReads: instrument.counts.otherRectReads,
        changedItems
      });
    }
  } finally {
    instrument.restore();
  }
  return results;
}

// A real card move must still reach the minimap through the dirty path:
// move one card element, let MutationObserver deliver, then update.
async function dirtyControl() {
  const budget = window.__fwLarge;
  const card = budget.board.querySelector('.fx-card');
  const index = [...budget.board.querySelectorAll('.fx-card,.node')].indexOf(card);
  const item = () => budget.root.querySelectorAll('.canvas-map-item')[index];
  const before = item().style.left;
  const expected = parseFloat(before) + (40 / budget.payload.width) * 100;
  card.style.left = (parseInt(card.style.left, 10) + 40) + 'px';
  await new Promise(r => setTimeout(r, 0));
  budget.map.update();
  const moved = item().style.left;
  card.style.left = parseInt(card.style.left, 10) - 40 + 'px';
  await new Promise(r => setTimeout(r, 0));
  budget.map.update();
  return { before, moved, expected, restored: item().style.left, cardLeft: card.style.left };
}

async function largeCleanup() {
  const budget = window.__fwLarge;
  const instrument = window.__fwLargeInstrument;
  const out = { disposed: false };
  try { instrument?.restore(); } catch { out.restoreFailed = true; }
  try { if (budget?.updateFrame) cancelAnimationFrame(budget.updateFrame); } catch {}
  try { budget?.camera?.dispose(); } catch { out.disposeFailed = true; }
  try { budget?.map?.dispose(); } catch { out.disposeFailed = true; }
  try { budget?.frames?.dispose(); } catch { out.disposeFailed = true; }
  try { budget?.view?.wires?.dispose(); } catch { out.disposeFailed = true; }
  out.disposed = Boolean(budget?.camera && budget?.map && budget?.frames && budget?.view);
  try { budget?.root?.remove(); } catch { out.removeFailed = true; }
  document.getElementById('fw-large-graph')?.remove();
  delete window.__fwLarge;
  delete window.__fwLargeInstrument;
  delete window.__fwInMap;
  out.leftover = document.querySelectorAll('#fw-large-graph').length;
  out.instrumentLeft = Boolean(window.__fwLargeInstrument);
  return out;
}

export async function largeGraphChecks(page) {
  const scene = budgetScene(16);
  validateBudgetScene(scene);
  const payload = {
    racks: Object.fromEntries(scene.racks),
    edges: scene.mix.edges.map(item => ({ id: item.id, sourceNode: item.sourceNode,
      destinationNode: item.destinationNode, enabled: item.enabled })),
    session: scene.session, paths: scene.paths, locations: scene.locations,
    width: scene.width, height: scene.height
  };
  const trafficBefore = await page.evaluate(() => window.traffic.length);
  try {
    const mount = await page.evaluate(mountLargeGraph, payload);
    assert.equal(mount.cards, 256, '256 cards');
    assert.equal(mount.wires, 80, '80 wires');
    assert.equal(mount.channels, 16, '16 channels');
    assert.equal(mount.mapItems, 272, '272 minimap items (256 cards + 16 channels)');
    assert.ok(mount.mapVisible, 'minimap visible on the large board');
    assert.equal(mount.scale, 1, 'starts at scale 1');
    console.log(`large graph: cards=${mount.cards} wires=${mount.wires} channels=${mount.channels} ` +
      `mapItems=${mount.mapItems} board=${payload.width}x${payload.height}`);
    const baseline = await page.evaluate(() => ({
      map: window.__fwLarge.snapshotMap(),
      wires: window.__fwLarge.wireDs(),
      cards: window.__fwLarge.cardPositions(),
      scale: window.__fwLarge.camState.camera.scale,
      tx: window.__fwLarge.camState.camera.tx,
      ty: window.__fwLarge.camState.camera.ty
    }));
    await page.locator('#fw-large-graph .viewport').focus();
    assert.equal(await page.evaluate(() => document.activeElement.className), 'viewport');
    const report = (label, steps) => {
      for (const s of steps) console.log(
        `${label} step=${s.step} scale=${s.scale} mapRectReads=${s.mapRectReads} ` +
        `mapOffsetReads=${s.mapOffsetReads} otherRectReads=${s.otherRectReads} ` +
        `changedItems=${s.changedItems} ms=${s.ms.toFixed(2)}`);
      console.log(`${label}: median mapRectReads=${median(steps.map(s => s.mapRectReads))} ` +
        `max=${Math.max(...steps.map(s => s.mapRectReads))} ` +
        `median ms=${median(steps.map(s => s.ms)).toFixed(2)} (observational)`);
    };
    const zoomIn = await page.evaluate(measureSteps, { kind: 'zoomIn', steps: ZOOM_STEPS });
    report('zoom-in', zoomIn);
    assert.ok(zoomIn.at(-1).scale > 1.5, 'zoom-in reached scale > 1.5');
    for (const s of zoomIn) {
      assert.equal(s.changedItems, 0, 'zoom must not repaint any minimap item');
      assert.ok(s.mapRectReads <= MAX_MAP_READS_PER_STEP,
        `zoom step ${s.step}: ${s.mapRectReads} minimap layout reads (limit ${MAX_MAP_READS_PER_STEP})`);
      assert.ok(s.mapOffsetReads <= MAX_MAP_OFFSET_READS_PER_STEP,
        `zoom step ${s.step}: ${s.mapOffsetReads} minimap offset reads`);
    }
    const zoomOut = await page.evaluate(measureSteps, { kind: 'zoomOut', steps: ZOOM_STEPS });
    report('zoom-out', zoomOut);
    assert.ok(Math.abs(zoomOut.at(-1).scale - 1) < 1e-6, 'zoom-out returns to scale 1');
    for (const s of zoomOut) {
      assert.equal(s.changedItems, 0, 'zoom must not repaint any minimap item');
      assert.ok(s.mapRectReads <= MAX_MAP_READS_PER_STEP,
        `zoom-out step ${s.step}: ${s.mapRectReads} minimap layout reads`);
      assert.ok(s.mapOffsetReads <= MAX_MAP_OFFSET_READS_PER_STEP,
        `zoom-out step ${s.step}: ${s.mapOffsetReads} minimap offset reads`);
    }
    const afterZoom = await page.evaluate(() => ({
      map: window.__fwLarge.snapshotMap(),
      wires: window.__fwLarge.wireDs(),
      cards: window.__fwLarge.cardPositions(),
      scale: window.__fwLarge.camState.camera.scale
    }));
    assert.equal(afterZoom.map, baseline.map, 'minimap geometry identical after zoom cycle');
    assert.deepEqual(afterZoom.wires, baseline.wires, 'wire geometry identical after zoom cycle');
    assert.deepEqual(afterZoom.cards, baseline.cards, 'card positions identical after zoom cycle');
    assert.equal(afterZoom.scale, 1, 'scale exactly 1 after zoom cycle');
    assert.equal(await page.evaluate(() => document.activeElement.className), 'viewport',
      'keyboard focus stays on the viewport through zoom');
    const pan = await page.evaluate(measureSteps, { kind: 'pan', steps: PAN_STEPS });
    report('pan', pan);
    for (const s of pan) {
      assert.equal(s.changedItems, 0, 'pan must not repaint any minimap item');
      assert.ok(s.mapRectReads <= MAX_MAP_READS_PER_STEP,
        `pan step ${s.step}: ${s.mapRectReads} minimap layout reads`);
    }
    const panBack = await page.evaluate(measureSteps, { kind: 'panBack', steps: PAN_STEPS });
    report('pan-back', panBack);
    const afterPan = await page.evaluate(() => ({
      map: window.__fwLarge.snapshotMap(), tx: window.__fwLarge.camState.camera.tx,
      ty: window.__fwLarge.camState.camera.ty
    }));
    assert.equal(afterPan.map, baseline.map, 'minimap geometry identical after pan cycle');
    assert.ok(Math.abs(afterPan.tx - baseline.tx) < 1e-6 && Math.abs(afterPan.ty - baseline.ty) < 1e-6,
      'camera returns to its starting translation after pan cycle');
    const dirty = await page.evaluate(dirtyControl);
    assert.ok(Math.abs(parseFloat(dirty.moved) - dirty.expected) < 0.011,
      `dirty card move reaches the minimap: ${dirty.before} -> ${dirty.moved} (expected ~${dirty.expected})`);
    assert.equal(dirty.restored, dirty.before, 'restoring the card restores its minimap item');
    assert.equal(await page.evaluate(() => window.traffic.length), trafficBefore,
      'the measurement posts nothing to the host');
    console.log(`large graph: dirty control ${dirty.before} -> ${dirty.moved} -> ${dirty.restored} ok; ` +
      'zoom/pan geometry, wires, cards, focus identical before/after');
  } finally {
    try { await page.evaluate(largeCleanup); }
    catch (error) { console.warn('large graph cleanup failed: ' + error.message); }
  }
}
