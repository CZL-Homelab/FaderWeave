// SPDX-License-Identifier: AGPL-3.0-only

const clamp = (value, min, max) => Math.max(min, Math.min(max, value));
const MIN_HOST_WIDTH = 720;
const ITEM_SELECTOR = '.fx-card,.node';
const GROUP_SELECTOR = '.fx-frame';
const WIRE_SELECTOR = '.wire';
const SVG_NS = 'http://www.w3.org/2000/svg';
const EDGE = 0.0005;
const WATCH_OPTIONS = { subtree:true, childList:true, attributeFilter:[
  'style','class','hidden','d','aria-pressed','data-selected','data-muted','data-bypass',
  'data-bypassed','data-chain-bypass','data-mixed','data-blocked'
] };
let sequence = 0;

function itemState(el) {
  const get = name => el.getAttribute?.(name);
  const selected = el.matches('.fx-selected,.selected,.is-selected,[aria-selected="true"],[data-selected="true"]') ||
    (el.matches('.node') && (get('aria-pressed') === 'true' ||
      !!el.querySelector('.node-id[aria-pressed="true"]')));
  const muted = get('data-muted') === 'true' || el.classList.contains('fx-muted') || el.classList.contains('muted');
  const bypassed = get('data-bypass') === 'true' || get('data-chain-bypass') === 'true' ||
    el.classList.contains('fx-bypassed') || el.classList.contains('bypassed');
  const offline = el.classList.contains('fx-offline') || get('data-offline') === 'true';
  const blocked = get('data-blocked') === 'true';
  return { selected, muted, bypassed, offline, blocked };
}

const pct = value => `${(value * 100).toFixed(3)}%`;

// A compact native-DOM overview for the graph surface. It owns only its
// presentation, its scroll subscription and pointer capture; graph state and
// commands stay with the caller. Board mutations are cached incrementally so
// large annotated graphs avoid rescanning and rebuilding every node on each
// update; scrolling only repaints the viewport box.
export function canvasMap({ board, viewport, zh, zoom, prefs={} } = {}) {
  const inert = () => ({ update() {}, dispose() {} });
  const host = viewport?.parentElement;
  if (typeof document === 'undefined' || !board || !viewport || !host) return inert();

  const doc = board.ownerDocument || document;
  const win = doc.defaultView || (typeof window !== 'undefined' ? window : null);
  const Observer = win?.MutationObserver || (typeof MutationObserver !== 'undefined' ? MutationObserver : null);
  const tr = (cn, en) => zh ? cn : en;
  const id = `canvas-map-${++sequence}`;
  const cleanups = [];
  const itemPool = new Map();
  const groupPool = new Map();
  const wirePool = new Map();

  const root = doc.createElement('div');
  root.className = 'canvas-map';
  root.dataset.canvasMap = '';
  root.hidden = true;

  const head = doc.createElement('div');
  head.className = 'canvas-map-head';

  const toggle = doc.createElement('button');
  toggle.type = 'button';
  toggle.className = 'canvas-map-toggle';
  toggle.setAttribute('aria-controls', id);

  const title = doc.createElement('span');
  title.className = 'canvas-map-title';
  title.textContent = tr('小地图', 'Minimap');

  const chevron = doc.createElement('span');
  chevron.className = 'canvas-map-chevron';
  chevron.setAttribute('aria-hidden', 'true');
  chevron.textContent = '▾';
  toggle.append(title, chevron);

  const linesToggle = doc.createElement('button');
  linesToggle.type = 'button';
  linesToggle.className = 'canvas-map-lines';
  linesToggle.textContent = tr('线路', 'Links');
  head.append(toggle, linesToggle);

  const body = doc.createElement('div');
  body.className = 'canvas-map-body';
  body.id = id;

  const map = doc.createElement('div');
  map.className = 'canvas-map-board';
  map.tabIndex = 0;
  map.setAttribute('role', 'group');
  map.setAttribute('aria-label', tr('小地图：点击或拖动跳转视图', 'Minimap: click or drag to move the view'));

  const groupLayer = doc.createElement('div');
  groupLayer.className = 'canvas-map-groups';
  groupLayer.setAttribute('aria-hidden', 'true');

  const wireLayer = doc.createElementNS(SVG_NS, 'svg');
  wireLayer.setAttribute('class', 'canvas-map-wires');
  wireLayer.setAttribute('aria-hidden', 'true');
  wireLayer.setAttribute('focusable', 'false');
  wireLayer.setAttribute('preserveAspectRatio', 'none');
  wireLayer.setAttribute('hidden', '');

  const items = doc.createElement('div');
  items.className = 'canvas-map-items';
  items.setAttribute('aria-hidden', 'true');

  const windowEl = doc.createElement('div');
  windowEl.className = 'canvas-map-view';
  windowEl.setAttribute('aria-hidden', 'true');

  map.append(groupLayer, wireLayer, items, windowEl);
  body.append(map);
  root.append(head, body);

  const hadHostClass = host.classList.contains('canvas-map-host');
  if (!hadHostClass) host.classList.add('canvas-map-host');
  host.append(root);

  let collapsed = !!prefs.collapsed;
  let userHidden = !!prefs.hidden;
  let showWires = prefs.wires !== false;
  let active = false;
  let disposed = false;
  let scrollBound = false;
  let dragPointer = null;

  // Incremental cache bookkeeping. Structural changes request a category
  // scan; attribute/state changes only refresh the affected element. Any
  // inactive period invalidates the cache so the next visible update is
  // complete, while hidden or collapsed maps do no work at all.
  const scan = { items: true, groups: true, wires: true };
  let geometryAll = true;
  let wiresAll = true;
  const dirtyItems = new Set();
  const dirtyGroups = new Set();
  const dirtyWires = new Set();
  let observer = null;
  let observing = false;
  let lastLayout = null;
  let lastMapSize = '';
  let lastViewBox = '';
  let lastViewSig = '';
  let lastRouteInset = null;

  function listen(target, type, fn, options) {
    if (!target) return;
    target.addEventListener(type, fn, options);
    cleanups.push(() => target.removeEventListener(type, fn, options));
  }

  function syncLines() {
    const hint = showWires ? tr('隐藏线路', 'Hide links') : tr('显示线路', 'Show links');
    linesToggle.title = hint;
    linesToggle.setAttribute('aria-label', hint);
    linesToggle.setAttribute('aria-pressed', String(showWires));
    root.classList.toggle('canvas-map-no-lines', !showWires);
  }

  function syncToggle() {
    body.hidden = collapsed;
    root.classList.toggle('canvas-map-collapsed', collapsed);
    toggle.setAttribute('aria-expanded', String(!collapsed));
    const hint = collapsed ? tr('展开小地图', 'Expand minimap') : tr('折叠小地图', 'Collapse minimap');
    toggle.title = hint;
    toggle.setAttribute('aria-label', hint);
  }
  syncToggle();
  syncLines();

  function positionAboveRoute() {
    let inset = 0;
    const route = host.querySelector('.graph-route');
    if (route && route.isConnected) {
      const surface = host.getBoundingClientRect();
      const box = route.getBoundingClientRect();
      if (box.height > 0 && box.bottom > surface.top && box.top < surface.bottom) {
        inset = Math.max(0, surface.bottom - box.top);
      }
    }
    const bottom = Math.ceil(inset) + 12;
    if (lastRouteInset === bottom) return;
    lastRouteInset = bottom;
    root.style.setProperty('--canvas-map-bottom', `${bottom}px`);
  }

  // Never track meter bars, moving pulses or alignment guides. The host
  // coalesces update calls. This observer only records which geometry changed.
  function processMutations(records) {
    for (const {target:el,type} of records) {
      if (type==='childList') {
        if (el===board) scan.items=true;
        else if (el.matches('.wires,.fx-links')) scan.wires=true;
        else if (el.matches('.fx-frame-layer')) scan.groups=true;
        else if (el.matches('.nodes')) scan.items=true;
      } else if (itemPool.has(el)) dirtyItems.add(el);
      else if (groupPool.has(el)) dirtyGroups.add(el);
      else if (wirePool.has(el)) dirtyWires.add(el);
      else if (el.matches('.line') && wirePool.has(el.parentElement)) dirtyWires.add(el.parentElement);
    }
  }

  function bindObserver() {
    if (observing || disposed || !Observer) return;
    if (!observer) {
      observer = new Observer(records => {
        if (!disposed && observing) processMutations(records);
      });
    }
    observer.observe(board, WATCH_OPTIONS);
    observing = true;
  }

  function stopObserver() {
    if (!observing) return;
    observing = false;
    try { observer?.disconnect(); } catch { /* Already disconnected. */ }
  }

  function drainMutations() {
    if (!observing || !observer || typeof observer.takeRecords !== 'function') return;
    const records = observer.takeRecords();
    if (records.length) processMutations(records);
  }

  function invalidate() {
    scan.items = true;
    scan.groups = true;
    scan.wires = true;
    geometryAll = true;
    wiresAll = true;
    dirtyItems.clear();
    dirtyGroups.clear();
    dirtyWires.clear();
  }

  function newRecord(el) {
    return { el, node: null, valid: false, measured: false, sig: null };
  }

  function dropRecord(pool, el) {
    const record = pool.get(el);
    if (!record) return;
    if (record.node) record.node.remove();
    pool.delete(el);
  }

  function measureItem(el, br) {
    const r = el.getBoundingClientRect();
    if (!(r.width > 0) || !(r.height > 0)) return null;
    const x = clamp((r.left - br.left) / br.width, 0, 1);
    const y = clamp((r.top - br.top) / br.height, 0, 1);
    const right = clamp((r.right - br.left) / br.width, 0, 1);
    const bottom = clamp((r.bottom - br.top) / br.height, 0, 1);
    const w = right - x, h = bottom - y;
    if (!(w > 0) || !(h > 0)) return null;
    return { fx: el.matches('.fx-card'), x, y, w, h, ...itemState(el) };
  }

  function measureGroup(el, br) {
    const r = el.getBoundingClientRect();
    if (!(r.width > 0) || !(r.height > 0)) return null;
    const x = clamp((r.left - br.left) / br.width, 0, 1);
    const y = clamp((r.top - br.top) / br.height, 0, 1);
    const right = clamp((r.right - br.left) / br.width, 0, 1);
    const bottom = clamp((r.bottom - br.top) / br.height, 0, 1);
    const w = right - x, h = bottom - y;
    if (!(w > 0) || !(h > 0)) return null;
    const selected = el.matches('.fx-frame-active,.fx-selected,.selected') || el.getAttribute('data-selected') === 'true';
    const { muted, bypassed, mixed } = el.dataset;
    return {
      x, y, w, h, selected, frameId:el.dataset.frameId || '',
      muted: muted === 'true',
      bypassed: bypassed === 'true',
      mixed: mixed === 'true'
    };
  }

  function measureWire(el) {
    if (el.hidden || el.style?.display === 'none' || el.classList.contains('fx-lines-hidden') || el.closest('[hidden]')) {
      return null;
    }
    const line = el.querySelector('.line') || el.querySelector('path:not(.hit):not(.under)');
    const d = line?.getAttribute('d');
    if (!d) return null;
    const current = el.classList.contains('current');
    return {
      d,
      current,
      selected: current || el.classList.contains('focused') ||
        el.classList.contains('selected') || el.classList.contains('fx-selected'),
      gated: el.classList.contains('gated'),
      bus: el.classList.contains('fx-bus'),
      offline: el.classList.contains('fx-unpatched') || el.classList.contains('offline'),
      dim: el.classList.contains('dim')
    };
  }

  function refresh(category,selector,pool,dirty,measure,br,all) {
    if (scan[category] || !observing) {
      const seen = new Set(board.querySelectorAll(selector));
      for (const el of pool.keys()) if (!seen.has(el)) dropRecord(pool,el);
      for (const el of seen) if (!pool.has(el)) pool.set(el,newRecord(el));
      scan[category] = false;
      all = true;
    }
    const changes = [];
    for (const el of all ? pool.keys() : dirty) {
      const record = pool.get(el);
      if (!record) continue;
      const data = measure(el,br);
      record.valid = !!data;
      if (data) Object.assign(record,data);
      changes.push(record);
    }
    dirty.clear();
    return changes;
  }

  function paintItems(changes) {
    let frag = null;
    for (const record of changes) {
      if (!record.valid) {
        if (record.node?.parentNode) record.node.remove();
        continue;
      }
      if (!record.node) {
        record.node = doc.createElement('span');
        record.node.setAttribute('aria-hidden', 'true');
        record.sig = null;
      }
      const kind = record.fx ? 'fx-card' : 'node';
      const cls = ['canvas-map-item', `canvas-map-item--${kind}`];
      if (record.selected) cls.push('canvas-map-item--selected');
      if (record.muted) cls.push('canvas-map-item--muted');
      if (record.bypassed) cls.push('canvas-map-item--bypassed');
      if (record.offline) cls.push('canvas-map-item--offline');
      if (record.blocked) cls.push('canvas-map-item--blocked');
      const className = cls.join(' ');
      const sig = [
        className,
        kind,
        record.selected ? 1 : 0,
        record.muted ? 1 : 0,
        record.bypassed ? 1 : 0,
        pct(record.x), pct(record.y), pct(record.w), pct(record.h)
      ].join('|');
      if (record.sig !== sig) {
        record.sig = sig;
        record.node.className = className;
        record.node.dataset.kind = kind;
        record.node.dataset.selected = String(record.selected);
        record.node.dataset.muted = String(record.muted);
        record.node.dataset.bypassed = String(record.bypassed);
        record.node.style.left = pct(record.x);
        record.node.style.top = pct(record.y);
        record.node.style.width = pct(record.w);
        record.node.style.height = pct(record.h);
      }
      if (record.node.parentNode !== items) {
        if (!frag) frag = doc.createDocumentFragment();
        frag.append(record.node);
      }
    }
    if (frag) items.append(frag);
  }

  function paintGroups(changes) {
    let frag = null;
    for (const record of changes) {
      if (!record.valid) {
        if (record.node?.parentNode) record.node.remove();
        continue;
      }
      if (!record.node) {
        record.node = doc.createElement('span');
        record.node.setAttribute('aria-hidden', 'true');
        record.sig = null;
      }
      const cls = ['canvas-map-group'];
      if (record.selected) cls.push('canvas-map-group--selected');
      if (record.muted) cls.push('canvas-map-group--muted');
      if (record.bypassed) cls.push('canvas-map-group--bypassed');
      if (record.mixed) cls.push('canvas-map-group--mixed');
      const className = cls.join(' ');
      const sig = [
        className,
        record.selected ? 1 : 0,
        record.muted ? 1 : 0,
        record.bypassed ? 1 : 0,
        record.mixed ? 1 : 0,
        record.frameId,
        pct(record.x), pct(record.y), pct(record.w), pct(record.h)
      ].join('|');
      if (record.sig !== sig) {
        record.sig = sig;
        record.node.className = className;
        if (record.frameId) record.node.dataset.frameId = record.frameId;
        else delete record.node.dataset.frameId;
        record.node.dataset.selected = String(record.selected);
        record.node.dataset.muted = String(record.muted);
        record.node.dataset.bypassed = String(record.bypassed);
        record.node.dataset.mixed = String(record.mixed);
        record.node.style.left = pct(record.x);
        record.node.style.top = pct(record.y);
        record.node.style.width = pct(record.w);
        record.node.style.height = pct(record.h);
      }
      if (record.node.parentNode !== groupLayer) {
        if (!frag) frag = doc.createDocumentFragment();
        frag.append(record.node);
      }
    }
    if (frag) groupLayer.append(frag);
  }

  function paintWires(changes) {
    let frag = null;
    for (const record of changes) {
      if (!record.valid) {
        if (record.node?.parentNode) record.node.remove();
        continue;
      }
      if (!record.node) {
        record.node = doc.createElementNS(SVG_NS, 'path');
        record.node.setAttribute('aria-hidden', 'true');
        record.node.setAttribute('vector-effect', 'non-scaling-stroke');
        record.sig = null;
      }
      const cls = ['canvas-map-wire'];
      if (record.bus) cls.push('canvas-map-wire--bus');
      if (record.gated) cls.push('canvas-map-wire--gated');
      if (record.offline) cls.push('canvas-map-wire--offline');
      if (record.dim) cls.push('canvas-map-wire--dim');
      if (record.current) cls.push('canvas-map-wire--current');
      if (record.selected) cls.push('canvas-map-wire--selected');
      const className = cls.join(' ');
      const sig = [
        className,
        record.current ? 1 : 0,
        record.selected ? 1 : 0,
        record.gated ? 1 : 0,
        record.d
      ].join('|');
      if (record.sig !== sig) {
        record.sig = sig;
        record.node.setAttribute('class', className);
        record.node.setAttribute('d', record.d);
        record.node.setAttribute('data-current', String(record.current));
        record.node.setAttribute('data-selected', String(record.selected));
        record.node.setAttribute('data-gated', String(record.gated));
      }
      if (record.node.parentNode !== wireLayer) {
        if (!frag) frag = doc.createDocumentFragment();
        frag.append(record.node);
      }
    }
    if (frag) wireLayer.append(frag);
  }

  function clearWires() {
    for (const record of wirePool.values()) record.node?.remove();
    wirePool.clear();
  }

  function sizeMap(br) {
    const maxW = 200, maxH = 140;
    const ratio = br.width / br.height;
    let w = maxW, h = w / ratio;
    if (h > maxH) {
      h = maxH;
      w = h * ratio;
    }
    if (w < 88) {
      w = 88;
      h = Math.min(maxH, w / ratio);
    }
    if (h < 56) {
      h = 56;
      w = Math.min(maxW, h * ratio);
    }
    const width = `${Math.max(1, w).toFixed(1)}px`;
    const height = `${Math.max(1, h).toFixed(1)}px`;
    const sig = `${width}|${height}`;
    if (sig === lastMapSize) return;
    lastMapSize = sig;
    root.style.setProperty('--canvas-map-width', width);
    root.style.setProperty('--canvas-map-height', height);
  }

  function visibleRect(br, vr, vw, vh) {
    const left = (vr.left || 0) + (viewport.clientLeft || 0);
    const top = (vr.top || 0) + (viewport.clientTop || 0);
    const x1 = Math.max(br.left, left);
    const y1 = Math.max(br.top, top);
    const x2 = Math.min(br.right, left + vw);
    const y2 = Math.min(br.bottom, top + vh);
    if (!(x2 > x1) || !(y2 > y1)) return null;
    const x = clamp((x1 - br.left) / br.width, 0, 1);
    const y = clamp((y1 - br.top) / br.height, 0, 1);
    const w = clamp((x2 - x1) / br.width, 0, 1 - x);
    const h = clamp((y2 - y1) / br.height, 0, 1 - y);
    return { x, y, w, h };
  }

  function paintViewport(vis) {
    if (!vis) {
      if (windowEl.hidden !== true) windowEl.hidden = true;
      lastViewSig = '';
      return;
    }
    const left = pct(vis.x), top = pct(vis.y), width = pct(vis.w), height = pct(vis.h);
    const sig = `${left}|${top}|${width}|${height}`;
    if (windowEl.hidden) windowEl.hidden = false;
    if (sig === lastViewSig) return;
    lastViewSig = sig;
    windowEl.style.left = left;
    windowEl.style.top = top;
    windowEl.style.width = width;
    windowEl.style.height = height;
  }

  function syncViewport(br, vw, vh) {
    if (disposed) return;
    const box = br || board.getBoundingClientRect();
    const vr = viewport.getBoundingClientRect();
    if (!(box.width > 0) || !(box.height > 0)) {
      paintViewport(null);
      return;
    }
    const width = vw ?? (viewport.clientWidth || vr.width);
    const height = vh ?? (viewport.clientHeight || vr.height);
    paintViewport(visibleRect(box, vr, width, height));
  }

  function onScroll() {
    if (!active || disposed) return;
    syncViewport();
  }

  function bindScroll() {
    if (scrollBound || disposed) return;
    viewport.addEventListener('scroll', onScroll, { passive: true });
    scrollBound = true;
  }

  function unbindScroll() {
    if (!scrollBound) return;
    viewport.removeEventListener('scroll', onScroll, { passive: true });
    scrollBound = false;
  }

  function finishDrag(pointerId) {
    if (dragPointer === null) return;
    if (pointerId !== undefined && pointerId !== dragPointer) return;
    const pointer = dragPointer;
    dragPointer = null;
    root.classList.remove('canvas-map-dragging');
    try {
      if (map.hasPointerCapture?.(pointer)) map.releasePointerCapture(pointer);
    } catch { /* The capture may already be gone. */ }
  }

  function deactivate() {
    active = false;
    finishDrag();
    unbindScroll();
    stopObserver();
    invalidate();
  }

  function scrollBy(dx, dy) {
    if (!Number.isFinite(dx) || !Number.isFinite(dy)) return;
    if (typeof viewport.scrollBy === 'function') viewport.scrollBy(dx, dy);
    else if (typeof viewport.scrollTo === 'function') viewport.scrollTo(viewport.scrollLeft + dx, viewport.scrollTop + dy);
    else {
      viewport.scrollLeft += dx;
      viewport.scrollTop += dy;
    }
  }

  function jump(event) {
    if (!active || disposed) return;
    const mr = map.getBoundingClientRect();
    const br = board.getBoundingClientRect();
    const vr = viewport.getBoundingClientRect();
    if (!(mr.width > 0) || !(mr.height > 0) || !(br.width > 0) || !(br.height > 0)) return;
    const u = clamp(((event.clientX || 0) - mr.left) / mr.width, 0, 1);
    const v = clamp(((event.clientY || 0) - mr.top) / mr.height, 0, 1);
    const left = (vr.left || 0) + (viewport.clientLeft || 0);
    const top = (vr.top || 0) + (viewport.clientTop || 0);
    const vw = viewport.clientWidth || vr.width;
    const vh = viewport.clientHeight || vr.height;
    scrollBy(br.left + u * br.width - (left + vw / 2),
      br.top + v * br.height - (top + vh / 2));
    syncViewport(br, vw, vh);
  }

  const pointerOf = event => event.pointerId ?? 0;

  listen(toggle, 'click', () => {
    if (disposed) return;
    prefs.collapsed = collapsed = !collapsed;
    syncToggle();
    if (collapsed) deactivate();
    update();
  });

  listen(linesToggle, 'click', event => {
    event.preventDefault();
    event.stopPropagation();
    if (disposed) return;
    prefs.wires = showWires = !showWires;
    syncLines();
    if (!showWires) {
      wireLayer.setAttribute('hidden', '');
      clearWires();
      scan.wires = true;
      dirtyWires.clear();
    }
    update();
  });

  listen(map, 'pointerdown', event => {
    if (!active || disposed || event.button !== 0 || event.isPrimary === false) return;
    event.preventDefault();
    dragPointer = pointerOf(event);
    root.classList.add('canvas-map-dragging');
    try { map.setPointerCapture?.(dragPointer); } catch { /* Pointer capture is optional. */ }
    jump(event);
  });

  listen(map, 'pointermove', event => {
    if (dragPointer === null || pointerOf(event) !== dragPointer) return;
    event.preventDefault();
    jump(event);
  });

  listen(map, 'pointerup', event => {
    if (dragPointer === null || pointerOf(event) !== dragPointer) return;
    finishDrag(dragPointer);
  });

  listen(map, 'pointercancel', event => {
    if (dragPointer !== null && pointerOf(event) === dragPointer) finishDrag();
  });

  listen(map, 'lostpointercapture', event => {
    if (dragPointer !== null && pointerOf(event) === dragPointer) finishDrag();
  });

  listen(map, 'click', event => {
    if (!active || disposed) return;
    event.preventDefault();
    jump(event);
  });

  listen(map, 'wheel', event => {
    if (!active || disposed || typeof zoom !== 'function') return;
    let dy = Number(event.deltaY) || 0;
    if (!dy) return;
    event.preventDefault();
    event.stopPropagation();
    if (event.deltaMode === 1) dy *= 16;
    else if (event.deltaMode === 2) dy *= viewport.clientHeight || 400;
    dy = clamp(dy, -240, 240);
    if (!dy) return;
    const factor = Math.exp(-dy * 0.0015);
    zoom(factor);
    jump(event);
    if (active && !disposed) syncViewport();
  }, { passive: false });

  listen(map, 'keydown', event => {
    if (!active || disposed) return;
    const step = event.shiftKey ? 0.25 : 0.1;
    const br = board.getBoundingClientRect();
    let dx = 0, dy = 0;
    if (event.key === 'ArrowLeft') dx = -br.width * step;
    else if (event.key === 'ArrowRight') dx = br.width * step;
    else if (event.key === 'ArrowUp') dy = -br.height * step;
    else if (event.key === 'ArrowDown') dy = br.height * step;
    else return;
    event.preventDefault();
    scrollBy(dx, dy);
    syncViewport(br);
  });

  listen(win, 'blur', () => finishDrag());

  listen(doc, 'keydown', event => {
    if (disposed || event.defaultPrevented || event.repeat || event.isComposing || event.ctrlKey || event.metaKey ||
        !event.altKey || !event.shiftKey || event.code !== 'KeyM' || doc.querySelector('dialog[open],.patch-menu') ||
        event.target.closest('input,textarea,select,[contenteditable]')) return;
    event.preventDefault();
    prefs.hidden = userHidden = !userHidden;
    if (userHidden) {
      deactivate();
      root.hidden = true;
    } else update();
  });

  listen(doc,'visibilitychange',()=>doc.hidden ? deactivate() : update());
  function update() {
    if (disposed || doc.hidden) return;
    if (userHidden || board.isConnected === false || viewport.isConnected === false || host.isConnected === false) {
      deactivate();
      root.hidden = true;
      return;
    }
    const hostWidth = Math.max(host.clientWidth || 0, host.offsetWidth || 0, host.getBoundingClientRect().width || 0);
    const br = board.getBoundingClientRect();
    const vr = viewport.getBoundingClientRect();
    const vw = viewport.clientWidth || vr.width;
    const vh = viewport.clientHeight || vr.height;
    if (hostWidth < MIN_HOST_WIDTH || !(br.width > 0) || !(br.height > 0) || !(vw > 0) || !(vh > 0)) {
      deactivate();
      root.hidden = true;
      return;
    }

    const vis = visibleRect(br, vr, vw, vh);
    const full = !!vis && vis.x <= EDGE && vis.y <= EDGE &&
      vis.x + vis.w >= 1 - EDGE && vis.y + vis.h >= 1 - EDGE;
    if (full) {
      deactivate();
      root.hidden = true;
      return;
    }

    root.hidden = false;
    body.hidden = collapsed;
    positionAboveRoute();
    sizeMap(br);
    if (collapsed) {
      if (active || scrollBound || observing) deactivate();
      return;
    }

    bindObserver();
    drainMutations();

    const logicalW = board.offsetWidth || br.width;
    const logicalH = board.offsetHeight || br.height;
    if (!lastLayout) {
      geometryAll = true;
    } else if (Math.abs(br.width - lastLayout.w) > 0.01 || Math.abs(br.height - lastLayout.h) > 0.01) {
      geometryAll = true;
    }
    lastLayout = { w: br.width, h: br.height, lw: logicalW, lh: logicalH };

    const groups = refresh('groups',GROUP_SELECTOR,groupPool,dirtyGroups,measureGroup,br,geometryAll);
    const cards = refresh('items',ITEM_SELECTOR,itemPool,dirtyItems,measureItem,br,geometryAll);
    let wires;
    if (showWires) {
      wireLayer.removeAttribute('hidden');
      const viewBox = `0 0 ${logicalW} ${logicalH}`;
      if (viewBox !== lastViewBox) {
        lastViewBox = viewBox;
        wireLayer.setAttribute('viewBox', viewBox);
      }
      wires = refresh('wires',WIRE_SELECTOR,wirePool,dirtyWires,measureWire,br,wiresAll);
    } else {
      wireLayer.setAttribute('hidden', '');
      scan.wires = true;
      dirtyWires.clear();
    }
    geometryAll = false;
    wiresAll = false;
    paintGroups(groups);
    paintItems(cards);
    if (showWires) paintWires(wires);
    paintViewport(vis);
    active = true;
    bindScroll();
  }

  function dispose() {
    if (disposed) return;
    disposed = true;
    deactivate();
    for (const off of cleanups) off();
    cleanups.length = 0;
    for (const record of itemPool.values()) record.node?.remove();
    itemPool.clear();
    for (const record of groupPool.values()) record.node?.remove();
    groupPool.clear();
    clearWires();
    root.remove();
    if (!hadHostClass && !host.querySelector('.canvas-map')) host.classList.remove('canvas-map-host');
  }

  return { update, dispose };
}
