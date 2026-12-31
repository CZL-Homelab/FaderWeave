// SPDX-License-Identifier: AGPL-3.0-only
// Independent ComfyUI parity acceptance audit for the single-layer canvas.
// Synthetic Node 24 only: no browser, no devices, no recordings, one process.
// Baseline: FaderWeave f9c427007b5fc07e42c8f95e10a19cc2501a1fe7.
// Upstream: ComfyUI_frontend f139c90ddbb00255dc312dc386aeea0af560311e.
// These tests pin the ported gesture, camera, hit-test, marquee and history
// semantics against the pinned upstream sources. Everything here is simulated
// evidence; real pointer, physical touchpad, mixed-DPI and accessibility gates
// are listed in docs/canvas-parity-audit.md and stay unproven by this file.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

import { CanvasPointer, DragAndScale, WheelNavigation } from '../third_party/litegraph/navigation.js';
import { calculateEdgePanSpeed, REFERENCE_FRAME_MS, STALL_LIMIT_MS } from '../third_party/comfyui/edgePan.js';
import { itemsInRect, marqueeSelectsLinks } from '../third_party/litegraph/marquee.js';
import { containsCenter, containsRect, isPointInRect, overlapBounding } from '../third_party/litegraph/groups.js';
import { applyMarqueeSelection, resolveClickSelection, resolveMarqueeSelection } from '../third_party/comfyui/selectionIntent.js';
import { marqueeHits, selectMarquee } from '../apps/studio/canvas-marquee.mjs';
import { canvasCamera, edgePan } from '../apps/studio/canvas-camera.mjs';
import { boardPoint } from '../apps/studio/canvas-wires.mjs';
import { beginVisual, restoreVisual } from '../apps/studio/canvas-journal.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { emptyGraph, makePreset, mixSnapshot } from '../packages/routes/workflow.mjs';

const UPSTREAM = 'f139c90ddbb00255dc312dc386aeea0af560311e';
const rect = (x, y, w, h) => ({ x, y, width: w, height: h, left: x, top: y, right: x + w, bottom: y + h });
const read = rel => readFileSync(fileURLToPath(new URL(rel, import.meta.url)), 'utf8');
const close = (a, b, eps = 1e-9, why = '') => assert.ok(Math.abs(a - b) < eps, why + ': ' + a + ' != ' + b);

// Deterministic clock plus timer registry for the wheel device detection.
class FakeClock {
  constructor() { this.now = 0; this.timers = new Map(); this.cleared = []; this.next = 1; }
  install() {
    this.savedPerf = Object.getOwnPropertyDescriptor(globalThis, 'performance');
    this.savedSet = globalThis.setTimeout;
    this.savedClear = globalThis.clearTimeout;
    Object.defineProperty(globalThis, 'performance', { value: { now: () => this.now }, configurable: true, writable: true });
    globalThis.setTimeout = (fn, ms) => { const id = this.next++; this.timers.set(id, { fn, at: this.now + ms }); return id; };
    globalThis.clearTimeout = id => { this.cleared.push(id); this.timers.delete(id); };
  }
  advance(ms) {
    const target = this.now + ms;
    for (;;) {
      let due;
      for (const [id, t] of this.timers) if (t.at <= target && (!due || t.at < due.t.at)) due = { id, ...t };
      if (!due) break;
      this.now = due.at;
      this.timers.delete(due.id);
      due.fn();
    }
    this.now = target;
  }
  restore() {
    Object.defineProperty(globalThis, 'performance', this.savedPerf);
    globalThis.setTimeout = this.savedSet;
    globalThis.clearTimeout = this.savedClear;
  }
}

function withPlatform(platform, run) {
  const saved = Object.getOwnPropertyDescriptor(globalThis, 'navigator');
  Object.defineProperty(globalThis, 'navigator', { value: { platform }, configurable: true, writable: true });
  try { return run(); } finally { Object.defineProperty(globalThis, 'navigator', saved); }
}

const wheel = (over = {}) => ({
  deltaX: 0, deltaY: 0, ctrlKey: false, metaKey: false, shiftKey: false, altKey: false,
  clientX: 400, clientY: 300, target: { closest: () => null }, defaultPrevented: false,
  preventDefault() { this.defaultPrevented = true; }, ...over
});
const element = (x = 0, y = 0, w = 800, h = 600) => ({ getBoundingClientRect: () => rect(x, y, w, h) });
const cameraTransform = board => {
  const m = /^translate\(([-\d.e+]+)px,([-\d.e+]+)px\) scale\(([-\d.e+]+)\)$/.exec(board.style.transform);
  assert.ok(m, 'transform shape: ' + board.style.transform);
  return [+m[1], +m[2], +m[3]];
};

// Viewport stub whose native scroll quantizes to device pixels, like a
// high-DPI browser. The camera must absorb the remainder in the transform.
function cameraHost({ dpr = 1, width = 966, height = 440, mode = 'standard' } = {}) {
  const quantize = v => Math.round(v * dpr) / dpr;
  const viewport = {
    offsetWidth: width, offsetHeight: height, scrollLeft: 0, scrollTop: 0, rawX: 0, rawY: 0, quantized: 0,
    scrollTo(x, y) {
      this.rawX = x; this.rawY = y;
      this.scrollLeft = quantize(x); this.scrollTop = quantize(y);
      if (this.scrollLeft !== x || this.scrollTop !== y) this.quantized++;
    },
    getBoundingClientRect: () => rect(0, 0, width, height)
  };
  const bounds = { style: {} };
  const board = { style: {}, offsetWidth: 1764, offsetHeight: 740, parentElement: bounds };
  const state = {};
  const seen = [];
  const camera = canvasCamera({ board, viewport, state, navigation: { mode }, changed: s => seen.push(s) });
  const origin = () => [state.camera.tx - viewport.scrollLeft, state.camera.ty - viewport.scrollTop];
  const worldUnder = p => [(p[0] - origin()[0]) / state.camera.scale, (p[1] - origin()[1]) / state.camera.scale];
  return { camera, state, viewport, board, bounds, seen, origin, worldUnder };
}

test('vendored camera ports cite the pinned upstream revision', () => {
  const pins = JSON.parse(read('../third_party/upstreams.json'));
  assert.equal(pins.reviewed, '2026-12-31');
  for (const key of ['comfyGraphModel', 'liteGraphNavigation', 'liteGraphGroups']) {
    assert.equal(pins[key].revision, UPSTREAM, key);
    for (const blob of Object.values(pins[key].sourceBlobs)) assert.match(blob, /^[0-9a-f]{40}$/, key);
  }
  // The execution-order adaptation stays on its own older pin; record it.
  assert.match(pins.liteGraph.revision, /^[0-9a-f]{40}$/);
  assert.notEqual(pins.liteGraph.revision, UPSTREAM);
  for (const rel of ['../third_party/litegraph/navigation.js', '../third_party/litegraph/marquee.js',
    '../third_party/litegraph/slots.js', '../third_party/litegraph/groups.js',
    '../third_party/comfyui/selectionIntent.js', '../third_party/comfyui/edgePan.js']) {
    assert.ok(read(rel).includes('f139c90'), rel + ' must cite the pinned revision');
  }
});

// DragAndScale.changeScale keeps the upstream anchored-zoom acceptance:
// clamp, snap near one, and never move the world point under the center.
test('changeScale clamps, snaps near one and keeps the zoom anchor', () => {
  const ds = new DragAndScale(element(13, 29, 800, 600));
  ds.min_scale = 0.25; ds.max_scale = 4; ds.scale = 2; ds.offset = [17, -9];
  for (const [requested, expected] of [[8, 4], [0.01, 0.25], [1.005, 1], [1.02, 1.02]]) {
    ds.scale = 2; ds.offset = [17, -9];
    ds.changeScale(requested, [313, 229]);
    assert.equal(ds.scale, expected);
    const anchored = ds.convertCanvasToOffset([300, 200]);
    close(anchored[0], 133, 1e-5, 'anchor x moved');
    close(anchored[1], 109, 1e-5, 'anchor y moved');
  }
  ds.scale = 2; ds.offset = [17, -9];
  ds.changeScale(4, [313, 229]);
  ds.changeScale(2, [313, 229]);
  close(ds.offset[0], 17, 1e-5, 'offset x drifted');
  close(ds.offset[1], -9, 1e-5, 'offset y drifted');
  const smooth = new DragAndScale(element());
  smooth.scale = 1; smooth.changeScale(1.005, [400, 300], false);
  assert.equal(smooth.scale, 1.005, 'roundToScaleOne=false must not snap');
});

test('equal-scale changes are no-ops and the coordinate conversions invert', () => {
  const ds = new DragAndScale(element());
  ds.scale = 2; ds.offset = [5, 7];
  ds.changeScale(2, [999, 999]);
  assert.deepEqual(ds.offset, [5, 7]);
  for (const scale of [0.25, 1, 1.25, 4]) {
    ds.scale = scale; ds.offset = [-30, -20];
    const back = ds.convertOffsetToCanvas(ds.convertCanvasToOffset([300, 200]));
    close(back[0], 300, 1e-9); close(back[1], 200, 1e-9);
  }
  ds.scale = 2; ds.offset = [0, 0];
  const anchor = ds.convertCanvasToOffset([400, 300]);
  ds.changeDeltaScale(1.25);
  assert.equal(ds.scale, 2.5);
  const after = ds.convertCanvasToOffset([400, 300]);
  close(after[0], anchor[0], 1e-9); close(after[1], anchor[1], 1e-9);
});

test('mouseDrag pans in world units and the default zoom centre is the rect centre', () => {
  const ds = new DragAndScale(element());
  ds.scale = 2; ds.mouseDrag(10, 5);
  assert.deepEqual(ds.offset, [5, 2.5]);
  const plain = new DragAndScale(element(0, 0, 800, 600));
  plain.scale = 1; plain.offset = [0, 0];
  const anchor = plain.convertCanvasToOffset([400, 300]);
  plain.changeScale(2);
  const after = plain.convertCanvasToOffset([400, 300]);
  close(after[0], anchor[0], 1e-9, 'rect centre must anchor the zoom');
  close(after[1], anchor[1], 1e-9);
});

// WheelNavigation.processMouseWheel is the extraction of
// LGraphCanvas.processMouseWheel at the pinned revision.
test('mouse wheel zoom steps by 1.1 around the pointer and snaps back at one', () => {
  withPlatform('Linux x86_64', () => {
    const ds = new DragAndScale(element());
    const nav = new WheelNavigation(ds);
    const anchor = ds.convertCanvasToOffset([400, 300]);
    for (const [dy, expected] of [[-120, 1.1], [-120, 1.21], [120, 1.1], [120, 1]]) {
      const e = wheel({ ctrlKey: true, deltaY: dy });
      nav.processMouseWheel(e, 'pan');
      assert.equal(e.defaultPrevented, true);
      close(ds.scale, expected, 1e-9, 'wheel scale');
      const after = ds.convertCanvasToOffset([400, 300]);
      close(after[0], anchor[0], 1e-9, 'anchor x'); close(after[1], anchor[1], 1e-9, 'anchor y');
    }
    nav.dispose();
  });
});

test('trackpad pinch zooms smoothly and never snaps to one', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    const ds = new DragAndScale(element());
    ds.scale = 1;
    const nav = new WheelNavigation(ds);
    nav.processMouseWheel(wheel({ ctrlKey: true, deltaY: -0.5 }), 'pan');
    close(ds.scale, 1 + (-0.5) * (1 - 1.1) * 0.18, 1e-12, 'smooth factor');
    close(ds.scale, 1.009, 1e-12, 'the smooth path passes roundToScaleOne=false');
    ds.scale = 1;
    nav.processMouseWheel(wheel({ ctrlKey: true, deltaY: -120 }), 'pan');
    close(ds.scale, 3.16, 1e-9, 'trackpad factor applies to large deltas too');
    nav.dispose();
  } finally { clock.restore(); }
});

test('the zoom modifier needs ctrl or Mac meta and yields to alt or shift', () => {
  const zooms = (platform, over) => withPlatform(platform, () => {
    const ds = new DragAndScale(element());
    const nav = new WheelNavigation(ds);
    nav.processMouseWheel(wheel({ deltaY: 120, ...over }), 'pan');
    nav.dispose();
    return ds.scale !== 1;
  });
  assert.equal(zooms('MacIntel', { metaKey: true }), true);
  assert.equal(zooms('Linux x86_64', { metaKey: true }), false, 'meta pans off Mac');
  assert.equal(zooms('Linux x86_64', { ctrlKey: true }), true);
  assert.equal(zooms('Linux x86_64', { ctrlKey: true, altKey: true }), false);
  assert.equal(zooms('Linux x86_64', { ctrlKey: true, shiftKey: true }), false);
});

test('pan factors differ by device and shift maps vertical wheel to horizontal', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    withPlatform('Linux x86_64', () => {
      const ds = new DragAndScale(element());
      ds.scale = 2;
      const nav = new WheelNavigation(ds);
      nav.processMouseWheel(wheel({ deltaY: 120 }), 'pan');
      close(ds.offset[1], -120 * 1.008333 / 2, 1e-9, 'mouse factor 0.008333');
      assert.equal(ds.offset[0], 0);
      ds.offset = [0, 0];
      clock.advance(600);
      nav.processMouseWheel(wheel({ shiftKey: true, deltaY: 120 }), 'pan');
      close(ds.offset[0], -120 * 1.008333 / 2, 1e-9, 'shift pans horizontally');
      assert.equal(ds.offset[1], 0);
      ds.offset = [0, 0];
      clock.advance(600);
      nav.processMouseWheel(wheel({ deltaX: 10, deltaY: 20 }), 'pan');
      close(ds.offset[0], -10 * 1.18 / 2, 1e-9, 'trackpad factor 0.18');
      close(ds.offset[1], -20 * 1.18 / 2, 1e-9);
      nav.dispose();
    });
  } finally { clock.restore(); }
});

test('device detection steers the wheel path end to end', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    withPlatform('Linux x86_64', () => {
      const ds = new DragAndScale(element());
      ds.scale = 1;
      const nav = new WheelNavigation(ds);
      nav.processMouseWheel(wheel({ deltaY: -120 }), 'zoom');
      close(ds.scale, 1.1, 1e-9, 'first detent is a mouse step');
      clock.advance(600);
      nav.processMouseWheel(wheel({ deltaX: 4, deltaY: 4 }), 'zoom');
      close(ds.scale, 1.1 * 0.928, 1e-9, 'after cooldown a two-finger event zooms smoothly');
      nav.dispose();
    });
  } finally { clock.restore(); }
});

test('pinch detection switches to trackpad strictly below ten', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    const fresh = e => { const p = new CanvasPointer(); const r = p.isTrackpadGesture(e); p.dispose(); return r; };
    assert.equal(fresh(wheel({ ctrlKey: true, deltaY: 9.999 })), true);
    assert.equal(fresh(wheel({ ctrlKey: true, deltaY: 10 })), false);
    assert.equal(fresh(wheel({ ctrlKey: true, deltaY: -9.999 })), true);
    assert.equal(fresh(wheel({ ctrlKey: true, deltaY: -10 })), false);
  } finally { clock.restore(); }
});

test('the mouse pattern needs more than eighty or an existing mouse at sixty', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    const p = new CanvasPointer();
    assert.equal(p.isTrackpadGesture(wheel({ deltaX: 2, deltaY: 2 })), true, 'two-finger start');
    clock.advance(600);
    assert.equal(p.isTrackpadGesture(wheel({ deltaY: 120 })), false, 'hard detent returns to mouse');
    const q = new CanvasPointer();
    q.isTrackpadGesture(wheel({ deltaX: 2, deltaY: 2 }));
    clock.advance(600);
    assert.equal(q.isTrackpadGesture(wheel({ deltaY: 80 })), true, '80 is not above the threshold');
    clock.advance(600);
    assert.equal(q.isTrackpadGesture(wheel({ deltaY: 79.999 })), true);
    clock.advance(600);
    assert.equal(q.isTrackpadGesture(wheel({ deltaY: 60 })), true, 'the secondary threshold needs mouse mode');
    const r = new CanvasPointer();
    r.isTrackpadGesture(wheel({ deltaY: 120 }));
    clock.advance(600);
    assert.equal(r.isTrackpadGesture(wheel({ deltaY: 60 })), false, 'sixty keeps an existing mouse');
    p.dispose(); q.dispose(); r.dispose();
  } finally { clock.restore(); }
});

test('the cooldown blocks device switches for five hundred milliseconds', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    const p = new CanvasPointer();
    assert.equal(p.isTrackpadGesture(wheel({ deltaY: 120 })), false);
    clock.advance(100);
    assert.equal(p.isTrackpadGesture(wheel({ deltaX: 3, deltaY: 3 })), false, 'blocked inside the cooldown');
    clock.advance(400);
    assert.equal(p.isTrackpadGesture(wheel({ deltaX: 3, deltaY: 3 })), false, 'blocked events refresh the cooldown');
    clock.advance(500);
    assert.equal(p.isTrackpadGesture(wheel({ deltaX: 3, deltaY: 3 })), true, 'switch at exactly 500ms after the last event');
    clock.advance(500);
    assert.equal(p.isTrackpadGesture(wheel({ deltaY: 120 })), false, 'and back to mouse');
    p.dispose();
  } finally { clock.restore(); }
});

test('the linux wheel buffer keeps one event, reuses its timer and expires', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    const p = new CanvasPointer();
    p.isTrackpadGesture(wheel({ deltaX: 2, deltaY: 2 }));
    const first = wheel({ deltaY: 30 });
    p.isTrackpadGesture(first);
    assert.equal(p.bufferedLinuxEvent, first);
    assert.equal(clock.timers.size, 1, 'one outstanding buffer timer');
    const reused = wheel({ deltaY: 45 });
    p.isTrackpadGesture(reused);
    assert.equal(clock.timers.size, 1, 're-buffering reuses the single timer');
    assert.equal(p.bufferedLinuxEvent, reused);
    clock.advance(11);
    assert.equal(p.bufferedLinuxEvent, undefined, 'the buffer expires after 10ms');
    assert.equal(clock.timers.size, 0);
    p.isTrackpadGesture(wheel({ deltaX: 2, deltaY: 2 }));
    p.isTrackpadGesture(wheel({ deltaY: 30 }));
    clock.advance(5);
    assert.equal(p.isTrackpadGesture(wheel({ deltaY: 60 })), false, 'a multiple pattern within 10ms resolves to mouse');
    assert.equal(p.detectedDevice, 'mouse');
    assert.equal(p.bufferedLinuxEvent, undefined);
    clock.advance(600);
    assert.equal(p.isTrackpadGesture(wheel({ deltaX: 2, deltaY: 2 })), true, 'back to trackpad after the cooldown');
    p.isTrackpadGesture(wheel({ deltaY: 30 }));
    clock.advance(5);
    assert.equal(p.isTrackpadGesture(wheel({ deltaY: 45 })), true, 'a non-multiple stays a trackpad event');
    assert.equal(p.detectedDevice, 'trackpad');
    assert.equal(p.bufferedLinuxEvent.deltaY, 45, 'the buffer keeps the latest Linux candidate');
    p.dispose();
  } finally { clock.restore(); }
});

test('dispose clears the linux buffer and cancels the pending timer', () => {
  const clock = new FakeClock();
  clock.install();
  try {
    const p = new CanvasPointer();
    p.isTrackpadGesture(wheel({ deltaX: 2, deltaY: 2 }));
    p.isTrackpadGesture(wheel({ deltaY: 30 }));
    const id = p.linuxBufferTimeoutId;
    assert.ok(id !== undefined && clock.timers.has(id));
    p.dispose();
    assert.equal(p.bufferedLinuxEvent, undefined);
    assert.equal(p.linuxBufferTimeoutId, undefined);
    assert.ok(clock.cleared.includes(id), 'the pending timer is cancelled');
    assert.equal(clock.timers.size, 0);
  } finally { clock.restore(); }
});

// The V-check invariant, simulated: wheel cycles around a fixed pointer hold
// world coordinates at 100%, 125%, 150% and 200% display scale even when the
// native scroll quantizes to device pixels.
test('wheel cycles around a fixed pointer hold world coordinates at every display scale', () => {
  for (const dpr of [1, 1.25, 1.5, 2]) {
    const host = cameraHost({ dpr });
    host.camera.present(1764, 740, 1, false);
    assert.equal(host.state.camera.scale, 1);
    const start = [host.state.camera.tx, host.state.camera.ty];
    const anchor = host.worldUnder([300, 200]);
    close(anchor[0], 300, 1e-9); close(anchor[1], 200, 1e-9);
    const turn = dy => {
      host.camera.scroll(wheel({ ctrlKey: true, deltaY: dy, clientX: 300, clientY: 200 }));
      const under = host.worldUnder([300, 200]);
      close(under[0], anchor[0], 1e-6, 'dpr ' + dpr + ' lost the pointer anchor x');
      close(under[1], anchor[1], 1e-6, 'dpr ' + dpr + ' lost the pointer anchor y');
      const [tx, ty, s] = cameraTransform(host.board);
      close(tx, host.state.camera.tx, 1e-9, 'transform must follow the quantized scroll x');
      close(ty, host.state.camera.ty, 1e-9, 'transform must follow the quantized scroll y');
      assert.ok(s > 0 && Number.isFinite(s));
    };
    for (let i = 0; i < 3; i++) turn(-120);
    close(host.state.camera.scale, 1.331, 1e-9, 'three detents in');
    assert.equal(host.seen.length, 3);
    host.seen.forEach((s, i) => close(s, [1.1, 1.21, 1.331][i], 1e-9, 'changed() scale ' + i));
    for (let i = 0; i < 3; i++) turn(120);
    assert.equal(host.state.camera.scale, 1, 'the cycle snaps back exactly');
    close(host.state.camera.tx, start[0], 1e-9, 'round-trip tx');
    close(host.state.camera.ty, start[1], 1e-9, 'round-trip ty');
    assert.ok(host.bounds.style.width && host.bounds.style.height);
    // Half-device-pixel scroll targets only exist at 125% and 150%.
    if (dpr === 1.25 || dpr === 1.5) assert.ok(host.viewport.quantized > 0, 'dpr ' + dpr + ' never exercised quantization');
  }
});

test('scroll quantisation is absorbed by the transform and never by node data', () => {
  // At 125% the first detent scrolls to 30 logical pixels, which quantizes to
  // 30.4 device-snapped pixels. The residual must land in the transform.
  const host = cameraHost({ dpr: 1.25 });
  host.camera.present(1764, 740, 1, false);
  host.camera.zoom(1.1, { clientX: 300, clientY: 200 });
  close(host.viewport.rawX, 30, 1e-6, 'requested scroll');
  assert.equal(host.viewport.scrollLeft, 30.4, '30 * 1.25 = 37.5 rounds to 38 device pixels');
  close(host.origin()[0], -30, 1e-6, 'the world origin survives quantisation');
  const [tx] = cameraTransform(host.board);
  close(tx, host.state.camera.tx, 1e-12, 'transform x');
  assert.ok(tx > 0.39 && tx < 0.41, 'the correction shows up in the transform: ' + tx);
  const under = host.worldUnder([300, 200]);
  close(under[0], 300, 1e-6, 'anchor x'); close(under[1], 200, 1e-6, 'anchor y');
});

test('fit centres the board, grow keeps the world origin and zoom clamps', () => {
  const host = cameraHost();
  host.camera.present(1764, 740, 0.5, true);
  assert.equal(host.state.camera.tx, 42);
  assert.equal(host.state.camera.ty, 35);
  const before = host.origin();
  host.camera.grow(1800, 760);
  assert.deepEqual(host.origin(), before, 'growing the board must not pan');
  host.camera.zoom(100, { clientX: 100, clientY: 100 });
  assert.equal(host.state.camera.scale, 10, 'max scale clamps');
  host.camera.zoom(0.001, { clientX: 100, clientY: 100 });
  assert.equal(host.state.camera.scale, 0.01, 'min scale clamps');
  assert.deepEqual(host.seen, [10, 0.01]);
});

test('wheel routing follows the navigation mode and skips editable targets', () => {
  const host = cameraHost();
  host.camera.present(1764, 740, 1, false);
  host.camera.scroll(wheel({ target: { closest: () => ({}) }, deltaY: 120 }));
  assert.equal(host.state.camera.scale, 1, 'standard mode leaves form controls alone');
  assert.deepEqual(host.seen, []);
  host.camera.scroll(wheel({ deltaY: 120 }));
  assert.equal(host.state.camera.scale, 1, 'plain wheel pans in standard mode');
  assert.deepEqual(host.seen, [1]);
  host.camera.scroll(wheel({ deltaY: -120 }));
  assert.equal(host.state.camera.scale, 1);
  const comfy = cameraHost({ mode: 'comfy' });
  comfy.camera.present(1764, 740, 1, false);
  comfy.camera.scroll(wheel({ deltaY: -120 }));
  close(comfy.state.camera.scale, 1.1, 1e-9, 'ComfyUI-style navigation zooms without ctrl');
  withPlatform('MacIntel', () => {
    const mac = cameraHost();
    mac.camera.present(1764, 740, 1, false);
    mac.camera.scroll(wheel({ metaKey: true, deltaY: -120 }));
    close(mac.state.camera.scale, 1.1, 1e-9, 'meta zooms on Mac');
  });
});

// Edge pan keeps the upstream speed curve; Studio owns frame scheduling.
test('edge pan speed matches the upstream curve', () => {
  assert.equal(calculateEdgePanSpeed(400, 0, 800, 1, 15), 0);
  assert.equal(calculateEdgePanSpeed(25, 0, 800, 2, 15), -3.75);
  assert.equal(calculateEdgePanSpeed(775, 0, 800, 2, 15), 3.75);
  assert.equal(calculateEdgePanSpeed(-5, 0, 800, 1, 15), -15, 'outside the viewport pans at full speed');
  assert.equal(calculateEdgePanSpeed(805, 0, 800, 1, 15), 15);
  assert.equal(calculateEdgePanSpeed(0, 0, 800, 1, 15), -15, 'exactly on the edge');
  assert.equal(calculateEdgePanSpeed(50, 0, 800, 1, 15), 0, 'the threshold is exclusive');
  assert.ok(Math.abs(calculateEdgePanSpeed(49.999, 0, 800, 1, 15)) < 1e-3);
  assert.equal(calculateEdgePanSpeed(25, 0, 800, 1, 0), 0);
  assert.equal(calculateEdgePanSpeed(25, 0, 800, 1, -5), 0);
  assert.equal(STALL_LIMIT_MS, 50);
  assert.equal(REFERENCE_FRAME_MS, 1000 / 60);
});

test('edge pan owns one frame, stops at rest and honours hidden views', () => {
  const clock = new FakeClock();
  clock.install();
  const queue = [];
  const savedRaf = globalThis.requestAnimationFrame;
  const savedCaf = globalThis.cancelAnimationFrame;
  const hadDoc = 'document' in globalThis;
  const savedDoc = hadDoc ? Object.getOwnPropertyDescriptor(globalThis, 'document') : null;
  globalThis.requestAnimationFrame = fn => { queue.push(fn); return queue.length; };
  globalThis.cancelAnimationFrame = id => { if (Number.isInteger(id)) queue[id - 1] = undefined; };
  Object.defineProperty(globalThis, 'document', { value: { hidden: false }, configurable: true, writable: true });
  const makeViewport = blocked => ({
    isConnected: true,
    getBoundingClientRect: () => rect(0, 0, 800, 600),
    scrollLeft: 0, scrollTop: 0,
    scrollBy(dx, dy) { if (!blocked) { this.scrollLeft += dx; this.scrollTop += dy; } }
  });
  const pending = () => queue.filter(Boolean).length;
  const step = () => {
    const index = queue.findIndex(Boolean);
    if (index < 0) return false;
    const fn = queue[index];
    queue[index] = undefined;
    fn();
    return true;
  };
  try {
    const viewport = makeViewport(false);
    const redrawn = [];
    const pan = edgePan(viewport, e => redrawn.push(e));
    pan.update(wheel({ clientX: 790, clientY: 300 }));
    assert.equal(pending(), 1, 'one outstanding frame while held at the edge');
    pan.update(wheel({ clientX: 791, clientY: 300 }));
    assert.equal(pending(), 1, 'a second update replaces the held pointer');
    assert.equal(step(), true);
    close(viewport.scrollLeft, 12.3, 1e-9, 'speed 15 ramps to 12.3 near the edge');
    assert.equal(redrawn.length, 1);
    assert.equal(pending(), 1, 'the next frame is scheduled while the pointer stays');
    pan.update(wheel({ clientX: 400, clientY: 300 }));
    assert.equal(pending(), 0, 'leaving the edge stops the loop');
    pan.update(wheel({ clientX: 790, clientY: 300 }));
    Object.defineProperty(globalThis.document, 'hidden', { value: true, configurable: true });
    step();
    assert.equal(pending(), 0, 'a hidden view stops painting its pan');
    Object.defineProperty(globalThis.document, 'hidden', { value: false, configurable: true });
    pan.update(wheel({ clientX: 790, clientY: 300 }));
    viewport.isConnected = false;
    step();
    assert.equal(pending(), 0, 'a disconnected viewport stops');
    const blocked = makeViewport(true);
    const panBlocked = edgePan(blocked, () => assert.fail('a blocked pan must not redraw'));
    panBlocked.update(wheel({ clientX: 790, clientY: 300 }));
    step();
    assert.equal(pending(), 0, 'a scroll that cannot move stops the loop');
    const janky = makeViewport(false);
    const panJanky = edgePan(janky, () => {});
    panJanky.update(wheel({ clientX: 790, clientY: 300 }));
    clock.advance(120);
    step();
    // Documented divergence: the port caps a stalled frame at 50ms while the
    // upstream tick allows the observed frame interval. See the audit doc.
    close(janky.scrollLeft, 36, 1e-9, 'a 120ms stall pans with the 50ms cap');
    pan.stop(); panBlocked.stop(); panJanky.stop();
  } finally {
    clock.restore();
    globalThis.requestAnimationFrame = savedRaf;
    globalThis.cancelAnimationFrame = savedCaf;
    if (savedDoc) Object.defineProperty(globalThis, 'document', savedDoc);
    else delete globalThis.document;
  }
});

test('link marquee gating mirrors upstream and only fires on an empty final selection', () => {
  const gate = e => marqueeSelectsLinks({ selectedItems: new Set() }, e);
  assert.equal(gate({}), true);
  assert.equal(marqueeSelectsLinks({ selectOnly: true, selectedItems: new Set() }, {}), false);
  assert.equal(marqueeSelectsLinks({ selectedItems: new Set(['a']) }, {}), false);
  assert.equal(marqueeSelectsLinks({ selectedItems: new Set() }, { shiftKey: true }), false);
  assert.equal(marqueeSelectsLinks({ selectedItems: new Set() }, { altKey: true }), false);
  const curve = {
    getBBox: () => ({ x: 0, y: 0, width: 12, height: 12 }),
    getTotalLength: () => 20,
    getPointAtLength: l => ({ x: l / 2, y: l / 2 })
  };
  const wire = { style: { display: '' }, getClientRects: () => [{}], querySelector: s => s === '.line' ? curve : null };
  const hidden = { style: { display: 'none' }, getClientRects: () => [{}], querySelector: () => curve };
  const noRects = { style: { display: '' }, getClientRects: () => [], querySelector: () => curve };
  const noLine = { style: { display: '' }, getClientRects: () => [{}], querySelector: () => null };
  const board = { querySelectorAll: () => [wire, hidden, noRects, noLine] };
  const graph = marqueeHits(new Map([['a', { x: 11, y: 11, w: 20, h: 20 }]]), new Map(), () => {}, () => []);
  // A plain box over empty space cuts the cable; a box enclosing cards does not.
  assert.deepEqual(selectMarquee(graph, [0, 0, 5, 5], [], {}, board).ids, [wire]);
  assert.deepEqual(selectMarquee(graph, [0, 0, 12, 12], [], {}, board).ids, ['a']);
  assert.deepEqual(selectMarquee(graph, [0, 0, 5, 5], ['b'], { shiftKey: true }, board).ids, ['b']);
  assert.equal(selectMarquee(graph, [0, 0, 5, 5], [], {}).ids.length, 0, 'no board, no wire search');
});

test('rect membership uses half-open edges, touching overlap and strict containment', () => {
  assert.equal(isPointInRect([0, 0], [0, 0, 4, 4]), true);
  assert.equal(isPointInRect([3.999, 3.999], [0, 0, 4, 4]), true);
  assert.equal(isPointInRect([4, 2], [0, 0, 4, 4]), false, 'the right edge is excluded');
  assert.equal(isPointInRect([2, 4], [0, 0, 4, 4]), false, 'the bottom edge is excluded');
  assert.equal(overlapBounding([0, 0, 4, 4], [4, 0, 4, 4]), true, 'touching bounds overlap');
  assert.equal(overlapBounding([0, 0, 4, 4], [4.1, 0, 4, 4]), false);
  assert.equal(containsRect([0, 0, 10, 10], [1, 1, 2, 2]), true);
  assert.equal(containsRect([0, 0, 10, 10], [0, 0, 10, 10]), false, 'identical bounds are not contained');
  assert.equal(containsCenter([0, 0, 4, 4], [2, 2, 4, 4]), false, 'a centre on the edge is outside');
  const graph = marqueeHits(new Map(), new Map(), () => {},
    () => [{ el: 'left', pos: [4, 5] }, { el: 'edge', pos: [5, 5] }]);
  assert.deepEqual(selectMarquee(graph, [0, 0, 5, 6], [], {}).ids, ['left'],
    'a reroute on the right edge stays outside the half-open rectangle');
  assert.equal(itemsInRect(graph, [0, 0, 6, 6]).size, 2);
});

test('the selection intent table matches the upstream branches', () => {
  const click = over => resolveClickSelection({
    hasItem: false, isSelected: false, modifiers: undefined,
    multiSelect: false, selectOnly: false, sticky: false, ...over
  });
  assert.equal(click({}), 'clear');
  assert.equal(click({ selectOnly: true }), 'none');
  assert.equal(click({ modifiers: { shiftKey: true } }), 'none', 'a toggled empty click keeps the selection');
  assert.equal(click({ modifiers: { shiftKey: true }, multiSelect: true }), 'clear');
  assert.equal(click({ hasItem: true, isSelected: false, selectOnly: true }), 'add');
  assert.equal(click({ hasItem: true, isSelected: true }), 'replace');
  assert.equal(click({ hasItem: true, isSelected: true, modifiers: { shiftKey: true } }), 'remove');
  assert.equal(click({ hasItem: true, isSelected: true, sticky: true, modifiers: { shiftKey: true } }), 'none');
  assert.equal(resolveMarqueeSelection({ shiftKey: true }), 'add');
  assert.equal(resolveMarqueeSelection({ altKey: true }), 'subtract');
  assert.equal(resolveMarqueeSelection({}), 'replace');
  assert.equal(resolveMarqueeSelection({ shiftKey: true, altKey: true }), 'add', 'shift wins over alt');
  const current = ['a', 'b'], enclosed = new Set(['b', 'c']);
  assert.deepEqual([...applyMarqueeSelection('add', current, enclosed)], ['a', 'b', 'c']);
  assert.deepEqual([...applyMarqueeSelection('subtract', current, enclosed)], ['a']);
  assert.deepEqual([...applyMarqueeSelection('replace', current, enclosed)], ['b', 'c']);
  const added = applyMarqueeSelection('add', current, enclosed);
  added.delete('a');
  assert.equal(current.includes('a'), true, 'results never alias the inputs');
});

test('one compound visual transaction restores cards, bends and membership together', () => {
  const positions = new Map([['a', { x: 0, y: 0 }], ['b', { x: 10, y: 10 }]]);
  const bends = new Map([['w1', [{ x: 5, y: 5 }]]]);
  const labels = new Map([['a', 'A']]);
  const colors = new Map([['a', 'red']]);
  let calls = 0, last;
  const end = beginVisual({}, [positions, bends, labels], ['a']);
  positions.set('a', { x: 30, y: 0 });
  positions.set('b', { x: 40, y: 10 });
  bends.get('w1').push({ x: 15, y: 5 });
  labels.delete('a');
  end((layout, before, after) => { calls++; last = { before, after }; });
  assert.equal(calls, 1, 'one gesture is one history step');
  assert.equal(last.before.changes.length, 4);
  assert.equal(last.after.changes.length, 4);
  restoreVisual(last.before);
  assert.deepEqual(positions.get('a'), { x: 0, y: 0 });
  assert.deepEqual(positions.get('b'), { x: 10, y: 10 });
  assert.deepEqual(bends.get('w1'), [{ x: 5, y: 5 }]);
  assert.equal(labels.get('a'), 'A');
  colors.set('a', 'blue');
  assert.equal(colors.get('a'), 'blue', 'unrelated maps are untouched');
  restoreVisual(last.after);
  assert.deepEqual(positions.get('a'), { x: 30, y: 0 }, 'the redo direction reapplies');
  const quiet = beginVisual({}, [positions], ['a']);
  quiet(() => assert.fail('an empty gesture records nothing'));
  assert.equal(calls, 1, 'a cancelled drag installs no history entry');
});

test('cancelling an edit leaves no history tag behind', () => {
  const history = canvasHistory();
  const base = studioMix(4, 2, true);
  const before = mixSnapshot(base);
  assert.equal(history.mark(before, mixSnapshot(base)), false, 'an unchanged graph is not a step');
  const after = mixSnapshot(base);
  after.racks = { s: makePreset('broadcast') };
  assert.equal(history.mark(before, after), true);
  const model = { mix: before };
  assert.equal(history.travel(model, [before], [], () => true), 'moved');
  assert.equal(history.travel(model, [], [before], () => true), 'none');
});

test('boardPoint maps client positions to world pixels independently of display scale', () => {
  for (const scale of [1, 1.25, 1.5, 2]) {
    const board = {
      offsetWidth: 1764, offsetHeight: 740,
      getBoundingClientRect: () => rect(50, 20, 1764 * scale, 740 * scale)
    };
    const at = boardPoint(board, { clientX: 50 + 100 * scale, clientY: 20 + 50 * scale });
    assert.deepEqual(at, { x: 100, y: 50 }, 'scale ' + scale);
    assert.deepEqual(boardPoint(board, { clientX: 40, clientY: 10 }), { x: 0, y: 0 }, 'clamped low');
    assert.deepEqual(boardPoint(board, { clientX: 50 + 2000 * scale, clientY: 20 + 900 * scale }),
      { x: 1764, y: 740 }, 'clamped high');
  }
  const collapsed = { offsetWidth: 1764, offsetHeight: 740, getBoundingClientRect: () => rect(0, 0, 0, 0) };
  assert.deepEqual(boardPoint(collapsed, { clientX: 5, clientY: 5 }), { x: 1764, y: 740 },
    'a zero-width rect divides by one, then clamps');
});
