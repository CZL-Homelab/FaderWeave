// SPDX-License-Identifier: AGPL-3.0-only
// Free reroute DRAFTS: session-only visual staging for a reroute knot that
// has no wire yet. Pure model first; a small DOM mount helper follows.
//
// A draft is never a route. Creating, moving, deleting and undoing drafts
// touch only this module's private state — never a graph snapshot, a mix,
// history (`model.past`, `edits.change`), audio, mutes, permissions or a
// saved scene. Conversion to a connected wire is gated by
// `validateDraftConversion`, which re-checks a candidate against a live
// port/graph snapshot using the same rules as workflow validation
// (ports exist, A/B compatibility, destination free, no feedback cycle).
// Until that gate passes with real endpoints the draft stays dangling and
// produces nothing.
//
// Upstream note (ComfyUI_frontend f139c90): `LGraph.createReroute(pos,
// before)` only splices a reroute into an existing link segment, and
// `LinkConnector.dragFromReroute` refuses a reroute with no first link.
// Upstream "floating" is a chain whose last reroute is unconnected to a
// slot; there is no empty-canvas free knot. This draft layer is therefore
// a Studio-only safe staging aid, NOT upstream parity.
//
// 草稿是仅限当前会话的视觉暂存：从不产生音频或改动路由。

export const REROUTE_DRAFT_HISTORY_LIMIT = 32;
export const MAX_REROUTE_DRAFTS = 64;

const ID_PATTERN = /^[\w.:-]{1,64}$/;

const isFiniteNumber = value => typeof value === 'number' && Number.isFinite(value);
const copyDraft = draft => ({ ...draft });
const snapshotOf = drafts => drafts.map(copyDraft);

function requirePoint(x, y) {
  if (!isFiniteNumber(x) || !isFiniteNumber(y)) {
    throw new TypeError('reroute draft position must be finite numbers');
  }
}

function requireId(id) {
  if (typeof id !== 'string' || !ID_PATTERN.test(id)) {
    throw new TypeError('reroute draft id must match ' + ID_PATTERN);
  }
}

// Every draft made by the store is unconnected. The only way a draft
// leaves the layer is a gated conversion, which removes it entirely.
export function isDanglingDraft(draft) {
  return Boolean(draft) && typeof draft === 'object' && draft.connected !== true;
}

export function rerouteDraftStatus(draft, zh = false) {
  if (isDanglingDraft(draft)) {
    return zh
      ? { dangling: true, label: '未连接的转接点草稿', hint: '连接端口以转换', text: '未连接的转接点草稿 · 连接端口以转换' }
      : { dangling: true, label: 'Dangling reroute draft', hint: 'Connect a port to convert', text: 'Dangling reroute draft · Connect a port to convert' };
  }
  return zh
    ? { dangling: false, label: '已连接的转接点', hint: '', text: '已连接的转接点' }
    : { dangling: false, label: 'Connected reroute', hint: '', text: 'Connected reroute' };
}

function normalizeEndpoints(endpoints) {
  if (!endpoints || typeof endpoints !== 'object') return null;
  const { from, to } = endpoints;
  if (typeof from !== 'string' || !from || typeof to !== 'string' || !to) return null;
  return { from, to, port: endpoints.port ?? 0 };
}

// Pure conversion gate. Reads `snapshot` only ({nodes, links} shaped like a
// workflow graph subset); never mutates the draft or the snapshot.
// Returns {ok: true, from, to, port} or {ok: false, reason}.
export function validateDraftConversion(draft, endpoints, snapshot) {
  if (!draft || typeof draft !== 'object') return { ok: false, reason: 'unknown-draft' };
  if (!isDanglingDraft(draft)) return { ok: false, reason: 'not-dangling' };
  const wanted = normalizeEndpoints(endpoints);
  if (!wanted) return { ok: false, reason: 'no-endpoints' };
  const { from, to, port } = wanted;
  if (!Number.isInteger(port) || port < 0 || port > 1) return { ok: false, reason: 'invalid-port' };
  if (!snapshot || !Array.isArray(snapshot.nodes) || !Array.isArray(snapshot.links)) {
    return { ok: false, reason: 'no-snapshot' };
  }
  const byId = new Map();
  for (const node of snapshot.nodes) {
    if (node && typeof node.id === 'string') byId.set(node.id, node);
  }
  if (!byId.has('src')) byId.set('src', { id: 'src', kind: 'source' });
  if (!byId.has('out')) byId.set('out', { id: 'out', kind: 'output' });
  const source = byId.get(from);
  if (!source) return { ok: false, reason: 'unknown-source' };
  const destination = byId.get(to);
  if (!destination) return { ok: false, reason: 'unknown-port' };
  if (from === 'rec' || to === 'src' || (from === 'out') !== (to === 'rec') ||
      source.kind === 'note' || destination.kind === 'note') {
    return { ok: false, reason: 'invalid-endpoint' };
  }
  if (port === 1 && destination.kind !== 'mix') return { ok: false, reason: 'incompatible-port' };
  if (snapshot.links.some(link => link && link.to === to && (link.port ?? 0) === port)) {
    return { ok: false, reason: 'occupied' };
  }
  if (from === to) return { ok: false, reason: 'cycle' };
  // Adding from→to closes a loop exactly when `to` already reaches `from`.
  const seen = new Set([to]);
  const queue = [to];
  while (queue.length) {
    const current = queue.pop();
    for (const link of snapshot.links) {
      if (!link || link.from !== current || seen.has(link.to)) continue;
      if (link.to === from) return { ok: false, reason: 'cycle' };
      seen.add(link.to);
      queue.push(link.to);
    }
  }
  return { ok: true, from, to, port };
}

export function createRerouteDraftStore(options = {}) {
  const historyLimit = Number.isInteger(options?.historyLimit) && options.historyLimit > 0
    ? options.historyLimit : REROUTE_DRAFT_HISTORY_LIMIT;
  const maxDrafts = Number.isInteger(options?.maxDrafts) && options.maxDrafts > 0
    ? options.maxDrafts : MAX_REROUTE_DRAFTS;
  let drafts = [];
  let undoStack = [];
  let redoStack = [];
  let nextNumber = 1;

  function pushHistory() {
    undoStack.push(snapshotOf(drafts));
    if (undoStack.length > historyLimit) undoStack.shift();
    redoStack = [];
  }

  function create(x, y, id) {
    requirePoint(x, y);
    if (drafts.length >= maxDrafts) throw new Error('Too many reroute drafts');
    let draftId = id;
    if (draftId === undefined) {
      do { draftId = 'draft-' + nextNumber++; } while (drafts.some(d => d.id === draftId));
    } else requireId(draftId);
    if (drafts.some(d => d.id === draftId)) throw new Error('Duplicate reroute draft id: ' + draftId);
    const draft = { id: draftId, x, y, connected: false, from: null, to: null, port: null };
    pushHistory();
    drafts.push(draft);
    return copyDraft(draft);
  }

  function move(id, x, y) {
    requirePoint(x, y);
    const draft = drafts.find(d => d.id === id);
    if (!draft) return false;
    if (draft.x === x && draft.y === y) return true;
    pushHistory();
    draft.x = x;
    draft.y = y;
    return true;
  }

  function remove(id) {
    const index = drafts.findIndex(d => d.id === id);
    if (index < 0) return false;
    pushHistory();
    drafts.splice(index, 1);
    return true;
  }

  function undo() {
    if (!undoStack.length) return false;
    redoStack.push(snapshotOf(drafts));
    drafts = undoStack.pop();
    return true;
  }

  function redo() {
    if (!redoStack.length) return false;
    undoStack.push(snapshotOf(drafts));
    if (undoStack.length > historyLimit) undoStack.shift();
    drafts = redoStack.pop();
    return true;
  }

  // Gated conversion: validates the live draft against the snapshot, and
  // only on success removes it (undoably, as a draft). On refusal nothing
  // changes and the draft stays dangling.
  function convert(id, endpoints, snapshot) {
    const draft = drafts.find(d => d.id === id);
    if (!draft) return { ok: false, reason: 'unknown-draft' };
    const gate = validateDraftConversion(draft, endpoints, snapshot);
    if (!gate.ok) return gate;
    pushHistory();
    drafts = drafts.filter(d => d.id !== id);
    return { ok: true, from: gate.from, to: gate.to, port: gate.port, draft: copyDraft(draft) };
  }

  return {
    create,
    move,
    remove,
    deleteDraft: remove,
    undo,
    redo,
    canUndo: () => undoStack.length > 0,
    canRedo: () => redoStack.length > 0,
    historyLength: () => undoStack.length,
    list: () => snapshotOf(drafts),
    get: id => {
      const draft = drafts.find(d => d.id === id);
      return draft ? copyDraft(draft) : undefined;
    },
    has: id => drafts.some(d => d.id === id),
    count: () => drafts.length,
    clear() {
      const removed = drafts.length;
      drafts = [];
      undoStack = [];
      redoStack = [];
      return removed;
    },
    checkConversion(id, endpoints, snapshot) {
      const draft = drafts.find(d => d.id === id);
      return validateDraftConversion(draft, endpoints, snapshot);
    },
    convert,
  };
}

// --- DOM mount helper -------------------------------------------------------
// Renders drafts on a supplied board element. Deliberately standalone:
// Studio's live viewport owns empty-space pointer handling in capture
// phase (canvas-frames), so this helper is NOT mounted there — a host that
// owns a board's empty-space gesture can mount it instead. It never calls
// edits.change, never writes to a graph, and clears on dispose.
// 挂载助手仅渲染草稿层；不挂入 Studio 的实时视口（空位手势由其捕获阶段处理）。

const UNDER_POINTER = '.fx-card,.node,.wire,.fx-knot,.fx-frame,.fx-port,.fx-reroute,.fw-reroute-draft';
const FIELD = 'input,select,textarea,[contenteditable]';

function draftBoardPoint(board, event) {
  const rect = board.getBoundingClientRect();
  const width = board.offsetWidth, height = board.offsetHeight;
  if (!rect.width || !width || !height) return null;
  return {
    x: Math.max(0, Math.min(width, Math.round((event.clientX - rect.left) * width / rect.width))),
    y: Math.max(0, Math.min(height, Math.round((event.clientY - rect.top) * height / rect.height))),
  };
}

export function mountRerouteDraftLayer(board, options = {}) {
  if (!board || typeof board.addEventListener !== 'function') {
    throw new TypeError('mountRerouteDraftLayer requires a board element');
  }
  if (typeof document === 'undefined') {
    throw new Error('mountRerouteDraftLayer requires a DOM');
  }
  const store = options.store ?? createRerouteDraftStore();
  const zh = Boolean(options.zh);
  const editable = typeof options.editable === 'function' ? options.editable : () => true;
  const lifetime = new AbortController();
  const on = (el, type, fn) => el.addEventListener(type, fn, { signal: lifetime.signal });
  const layer = document.createElement('div');
  layer.className = 'fw-reroute-draft-layer';
  layer.style.cssText = 'position:absolute;inset:0;overflow:visible;pointer-events:none;z-index:6';
  board.append(layer);
  let selectedId = null;
  let drag = null;

  function render() {
    layer.replaceChildren();
    for (const draft of store.list()) {
      const knot = document.createElement('div');
      knot.className = 'fw-reroute-draft' + (draft.id === selectedId ? ' fw-reroute-draft-selected' : '');
      knot.dataset.draftId = draft.id;
      knot.dataset.dangling = 'true';
      knot.setAttribute('role', 'button');
      knot.setAttribute('tabindex', '0');
      const status = rerouteDraftStatus(draft, zh);
      knot.setAttribute('aria-label', status.text);
      knot.title = status.text;
      knot.style.cssText = 'position:absolute;width:14px;height:14px;left:' + draft.x + 'px;top:' + draft.y +
        'px;transform:translate(-50%,-50%);border:2px dashed #c98a00;border-radius:50%;' +
        'background:rgba(255,255,255,.25);box-shadow:0 0 0 2px rgba(201,138,0,.35);' +
        'cursor:grab;pointer-events:auto;opacity:.95';
      if (draft.id === selectedId) {
        knot.style.borderStyle = 'solid';
        knot.style.background = '#c98a00';
      }
      const tag = document.createElement('span');
      tag.className = 'fw-reroute-draft-tag';
      tag.textContent = zh ? '未连接' : 'Dangling';
      tag.style.cssText = 'position:absolute;left:50%;top:100%;transform:translateX(-50%);' +
        'margin-top:3px;font-size:10px;line-height:1.4;color:#7a5200;background:rgba(255,255,255,.88);' +
        'padding:1px 4px;border:1px dashed #c98a00;border-radius:3px;white-space:nowrap;pointer-events:none';
      knot.append(tag);
      layer.append(knot);
    }
  }

  on(board, 'pointerdown', event => {
    if (event.button !== 0 || drag) return;
    const draftEl = event.target.closest?.('.fw-reroute-draft');
    if (draftEl) {
      const draft = store.get(draftEl.dataset.draftId);
      if (!draft) return;
      event.preventDefault();
      event.stopPropagation();
      selectedId = draft.id;
      const point = draftBoardPoint(board, event);
      drag = { id: draft.id, pointerId: event.pointerId, offsetX: draft.x - (point?.x ?? draft.x), offsetY: draft.y - (point?.y ?? draft.y) };
      try { board.setPointerCapture(event.pointerId); } catch { /* capture is best-effort */ }
      render();
      return;
    }
    if (!editable()) return;
    // Empty canvas only: no card, port, wire, frame or knot under the pointer.
    if (event.target.closest?.(UNDER_POINTER)) return;
    if (event.target !== board && event.target !== layer) return;
    const point = draftBoardPoint(board, event);
    if (!point) return;
    try {
      const draft = store.create(point.x, point.y);
      selectedId = draft.id;
      render();
    } catch { /* cap reached: leave the board unchanged */ }
  });

  on(board, 'pointermove', event => {
    if (!drag || event.pointerId !== drag.pointerId) return;
    const point = draftBoardPoint(board, event);
    if (!point) return;
    const draft = store.get(drag.id);
    if (!draft) { drag = null; return; }
    store.move(drag.id, point.x + drag.offsetX, point.y + drag.offsetY);
    const el = layer.querySelector('[data-draft-id="' + drag.id + '"]');
    if (el) {
      el.style.left = (point.x + drag.offsetX) + 'px';
      el.style.top = (point.y + drag.offsetY) + 'px';
    }
  });

  const endDrag = event => {
    if (drag && event.pointerId === drag.pointerId) drag = null;
  };
  on(board, 'pointerup', endDrag);
  on(board, 'pointercancel', endDrag);

  on(board, 'keydown', event => {
    if (event.target.closest?.(FIELD)) return;
    const mod = event.ctrlKey || event.metaKey;
    const code = String(event.key).toLowerCase();
    if (mod && code === 'z' && !event.shiftKey) {
      event.preventDefault();
      if (store.undo()) { if (!store.has(selectedId)) selectedId = null; render(); }
      return;
    }
    if ((mod && event.shiftKey && code === 'z') || (mod && code === 'y')) {
      event.preventDefault();
      if (store.redo()) { if (!store.has(selectedId)) selectedId = null; render(); }
      return;
    }
    if (!selectedId || !store.has(selectedId)) return;
    if ((code === 'delete' || code === 'backspace') && editable() && !event.repeat) {
      event.preventDefault();
      store.remove(selectedId);
      selectedId = null;
      render();
    }
  });

  render();
  return {
    layer,
    store,
    render,
    select(id) { selectedId = store.has(id) ? id : null; render(); },
    selectedId: () => selectedId,
    dispose() {
      lifetime.abort();
      layer.remove();
      drag = null;
      selectedId = null;
    },
  };
}
