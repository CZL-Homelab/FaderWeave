// SPDX-License-Identifier: AGPL-3.0-only

const clamp = (value, min, max) => Math.max(min, Math.min(max, value));
const MIN_HOST_WIDTH = 720;
const ITEM_SELECTOR = '.fx-card,.node';
const EDGE = 0.0005;
let sequence = 0;

// A compact native-DOM overview for the graph surface. It owns only its
// presentation, its scroll subscription and pointer capture; graph state and
// commands stay with the caller.
export function canvasMap({ board, viewport, zh } = {}) {
  const inert = () => ({ update() {}, dispose() {} });
  const host = viewport?.parentElement;
  if (typeof document === 'undefined' || !board || !viewport || !host) return inert();

  const doc = board.ownerDocument || document;
  const win = doc.defaultView || (typeof window !== 'undefined' ? window : null);
  const tr = (cn, en) => zh ? cn : en;
  const id = `canvas-map-${++sequence}`;
  const cleanups = [];
  const pool = new Map();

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
  head.append(toggle);

  const body = doc.createElement('div');
  body.className = 'canvas-map-body';
  body.id = id;

  const map = doc.createElement('div');
  map.className = 'canvas-map-board';
  map.tabIndex = 0;
  map.setAttribute('role', 'group');
  map.setAttribute('aria-label', tr('小地图：点击或拖动跳转视图', 'Minimap: click or drag to move the view'));

  const items = doc.createElement('div');
  items.className = 'canvas-map-items';
  items.setAttribute('aria-hidden', 'true');

  const windowEl = doc.createElement('div');
  windowEl.className = 'canvas-map-view';
  windowEl.setAttribute('aria-hidden', 'true');

  map.append(items, windowEl);
  body.append(map);
  root.append(head, body);

  const hadHostClass = host.classList.contains('canvas-map-host');
  if (!hadHostClass) host.classList.add('canvas-map-host');
  host.append(root);

  let collapsed = false;
  let active = false;
  let disposed = false;
  let scrollBound = false;
  let dragPointer = null;

  function listen(target, type, fn, options) {
    if (!target) return;
    target.addEventListener(type, fn, options);
    cleanups.push(() => target.removeEventListener(type, fn, options));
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
    root.style.setProperty('--canvas-map-bottom', `${Math.ceil(inset) + 12}px`);
  }

  function collect(br) {
    const entries = [];
    for (const el of board.querySelectorAll(ITEM_SELECTOR)) {
      if (el.isConnected === false || !board.contains(el)) continue;
      const r = el.getBoundingClientRect();
      if (!(r.width > 0) || !(r.height > 0)) continue;
      const x = clamp((r.left - br.left) / br.width, 0, 1);
      const y = clamp((r.top - br.top) / br.height, 0, 1);
      const right = clamp((r.right - br.left) / br.width, 0, 1);
      const bottom = clamp((r.bottom - br.top) / br.height, 0, 1);
      const w = right - x, h = bottom - y;
      if (!(w > 0) || !(h > 0)) continue;
      entries.push({ el, fx: el.matches('.fx-card'), x, y, w, h });
    }
    return entries;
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
      windowEl.hidden = true;
      return;
    }
    windowEl.hidden = false;
    windowEl.style.left = `${(vis.x * 100).toFixed(3)}%`;
    windowEl.style.top = `${(vis.y * 100).toFixed(3)}%`;
    windowEl.style.width = `${(vis.w * 100).toFixed(3)}%`;
    windowEl.style.height = `${(vis.h * 100).toFixed(3)}%`;
  }

  function paintItems(entries) {
    const frag = doc.createDocumentFragment();
    const keep = new Set();
    for (const item of entries) {
      keep.add(item.el);
      let node = pool.get(item.el);
      if (!node) {
        node = doc.createElement('span');
        node.className = 'canvas-map-item';
        node.setAttribute('aria-hidden', 'true');
        pool.set(item.el, node);
      }
      const kind = item.fx ? 'fx-card' : 'node';
      node.className = `canvas-map-item canvas-map-item--${kind}`;
      node.dataset.kind = kind;
      node.style.left = `${(item.x * 100).toFixed(3)}%`;
      node.style.top = `${(item.y * 100).toFixed(3)}%`;
      node.style.width = `${(item.w * 100).toFixed(3)}%`;
      node.style.height = `${(item.h * 100).toFixed(3)}%`;
      frag.append(node);
    }
    for (const [el, node] of pool) {
      if (!keep.has(el)) {
        node.remove();
        pool.delete(el);
      }
    }
    items.replaceChildren(frag);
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
    root.style.setProperty('--canvas-map-width', `${Math.max(1, w).toFixed(1)}px`);
    root.style.setProperty('--canvas-map-height', `${Math.max(1, h).toFixed(1)}px`);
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
    collapsed = !collapsed;
    syncToggle();
    if (collapsed) deactivate();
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

  function update() {
    if (disposed) return;
    if (board.isConnected === false || viewport.isConnected === false || host.isConnected === false) {
      deactivate();
      root.hidden = true;
      return;
    }
    positionAboveRoute();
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

    const entries = collect(br);
    const vis = visibleRect(br, vr, vw, vh);
    const full = !!vis && vis.x <= EDGE && vis.y <= EDGE &&
      vis.x + vis.w >= 1 - EDGE && vis.y + vis.h >= 1 - EDGE;
    if (!entries.length || full) {
      deactivate();
      root.hidden = true;
      return;
    }

    root.hidden = false;
    body.hidden = collapsed;
    sizeMap(br);
    if (collapsed) {
      deactivate();
      return;
    }

    paintItems(entries);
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
    pool.clear();
    root.remove();
    if (!hadHostClass && !host.querySelector('.canvas-map')) host.classList.remove('canvas-map-host');
  }

  update();
  return { update, dispose };
}
