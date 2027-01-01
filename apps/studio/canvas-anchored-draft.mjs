// SPDX-License-Identifier: AGPL-3.0-only
// Anchored reroute DRAFTS: a one-end-connected staging draft whose source
// end is anchored to an existing output port and whose free end is
// unconnected. Session-only visual state only.
//
// Upstream parity (ComfyUI_frontend f139c90): reroutes are spliced into an
// existing link segment, and "floating" means the far end of a real link
// chain is not yet connected to a slot. This module is that shape — an
// anchor on an existing output port plus a dangling free end — never a
// free point created from empty canvas (that visual-only staging model
// stays in canvas-reroute-draft.mjs, unmounted).
//
// Audit decision (why a standalone layer): `canvasCables` owns output-port
// drags (bubble-phase `pointerdown` on the board, ghost + `command('link')`
// on release) and `canvasFrames` registers capture-phase pointer handling
// on the viewport. There is no clean hook between "port pressed" and
// "cable drag started" — `selectKnot`/`beginBend` only cover reroute
// knots, and wire-segment hit-testing (`grabSegment`) stays inside
// `canvasWires`. Intercepting there would require duplicating the mature
// port resolution, anchor geometry and pointer-capture logic. So this
// module ships the pure state machine plus a DOM layer that registers
// capture-phase handlers ONLY while armed, fully removed on disarm,
// blur, cancel or dispose. `canvas-frames.mjs` and `canvas-cables.mjs`
// are untouched. Remaining limitation: anchoring is output-port only —
// anchoring on a wire segment is not exposed by the existing drag code.
//
// Safety: a draft never removes, bypasses or mutates an existing live
// wire, and never changes route, mute, permission or saved-scene state.
// It is removed only by cancel, draft-layer undo, or a gated commit.
// Commit goes through the host's existing validated edit path and only
// when `validateDraftConversion` (canvas-reroute-draft.mjs, reused
// unchanged) passes against a fresh snapshot: compatible port,
// authorized route, destination free, no cycle. Otherwise the draft
// stays dangling with a reason.
//
// 锚定草稿：源端固定在已有输出端口、自由端未连接；仅会话内视觉状态，
// 从不改动路由、静音、权限或已存场景。

import { wirePath } from './canvas-knots.mjs';
import { validateDraftConversion } from './canvas-reroute-draft.mjs';

export const ANCHORED_DRAFT_HISTORY_LIMIT = 32;
export const MAX_ANCHORED_DRAFTS = 1;

const ID_PATTERN = /^[\w.:-]{1,64}$/;
const isFiniteNumber = value => typeof value === 'number' && Number.isFinite(value);
const copyDraft = draft => ({ ...draft });
const snapshotOf = drafts => drafts.map(copyDraft);

function requireFinitePoint(x, y) {
  if (!isFiniteNumber(x) || !isFiniteNumber(y)) {
    throw new TypeError('anchored draft point must be finite numbers');
  }
}

function requireAnchor(anchor) {
  if (!anchor || typeof anchor !== 'object') throw new TypeError('anchored draft requires an anchor');
  if (typeof anchor.scope !== 'string' || !anchor.scope) throw new TypeError('anchored draft anchor scope must be a non-empty string');
  if (typeof anchor.id !== 'string' || !anchor.id) throw new TypeError('anchored draft anchor id must be a non-empty string');
  if (anchor.id === 'out' || anchor.id === 'rec') {
    throw new TypeError('anchored draft anchor must be an output port, not a terminal');
  }
  if (anchor.kind && typeof anchor.kind === 'string' && anchor.kind === 'note') {
    throw new TypeError('anchored draft anchor must not be a note');
  }
  if (!isFiniteNumber(anchor.x) || !isFiniteNumber(anchor.y)) {
    throw new TypeError('anchored draft anchor position must be finite numbers');
  }
}

// Every anchored draft is one-end-connected: anchored at `from`, free
// end unconnected (`to`/`port` stay null until a gated commit removes it).
export function isAnchoredDangling(draft) {
  return Boolean(draft) && typeof draft === 'object' &&
    draft.connected !== true && draft.to === null && draft.port === null;
}

export function anchoredDraftStatus(draft, zh = false) {
  if (isAnchoredDangling(draft)) {
    return zh
      ? { dangling: true, label: '已锚定，未连接', hint: '拖到输入端口以连接', text: '已锚定，未连接 · 拖到输入端口以连接' }
      : { dangling: true, label: 'Anchored, not connected', hint: 'Drag to an input port to connect', text: 'Anchored, not connected · Drag to an input port to connect' };
  }
  return zh
    ? { dangling: false, label: '已连接', hint: '', text: '已连接' }
    : { dangling: false, label: 'Connected', hint: '', text: 'Connected' };
}

const REASONS = {
  'unknown-draft': ['草稿不存在', 'Draft no longer exists'],
  'not-armed': ['请先启用锚定草稿模式', 'Arm anchored draft mode first'],
  'already-anchored': ['已有锚定草稿', 'An anchored draft already exists'],
  'unknown-source': ['源端口已不存在', 'Source port no longer exists'],
  'unknown-port': ['目标端口不存在', 'Destination port does not exist'],
  'no-endpoints': ['没有目标端口', 'No destination port'],
  'no-snapshot': ['无法读取当前图形', 'Cannot read the current graph'],
  'invalid-port': ['端口无效', 'Invalid port'],
  'invalid-endpoint': ['端口类型不匹配', 'Endpoint type does not match'],
  'incompatible-port': ['端口类型不匹配', 'Port type does not match'],
  'occupied': ['目标端口已被占用', 'Destination already connected'],
  'cycle': ['会形成反馈环路', 'Would create a feedback loop'],
  'unauthorized': ['当前不允许编辑', 'Editing is not allowed now'],
  'host-refused': ['主机拒绝了此连接', 'The host refused this connection'],
  'not-dangling': ['草稿已连接', 'Draft is already connected'],
};

export function anchoredDraftReasonText(reason, zh = false) {
  const pair = REASONS[reason];
  if (!pair) return zh ? '连接被拒绝' : 'Connection refused';
  return zh ? pair[0] : pair[1];
}

export function createAnchoredDraftStore(options = {}) {
  const historyLimit = Number.isInteger(options?.historyLimit) && options.historyLimit > 0
    ? options.historyLimit : ANCHORED_DRAFT_HISTORY_LIMIT;
  const maxDrafts = Number.isInteger(options?.maxDrafts) && options.maxDrafts > 0
    ? options.maxDrafts : MAX_ANCHORED_DRAFTS;
  let drafts = [];
  let undoStack = [];
  let redoStack = [];
  let armed = false;
  let nextNumber = 1;

  function pushHistory() {
    undoStack.push(snapshotOf(drafts));
    if (undoStack.length > historyLimit) undoStack.shift();
    redoStack = [];
  }

  function arm() { armed = true; return true; }
  function disarm() { armed = false; return true; }
  function isArmed() { return armed; }

  // Anchor-required creation. The draft starts dragging from the anchor;
  // its free end is unconnected until a gated commit removes the draft.
  function begin(anchor, freePoint, id) {
    if (!armed) throw new Error('Anchored draft requires armed mode');
    requireAnchor(anchor);
    if (!freePoint || typeof freePoint !== 'object') {
      throw new TypeError('anchored draft free end must be a finite {x, y} point');
    }
    requireFinitePoint(freePoint.x, freePoint.y);
    if (drafts.length >= maxDrafts) throw new Error('An anchored draft already exists');
    let draftId = id;
    if (draftId === undefined) {
      do { draftId = 'anchored-' + nextNumber++; } while (drafts.some(d => d.id === draftId));
    } else if (typeof draftId !== 'string' || !ID_PATTERN.test(draftId)) {
      throw new TypeError('anchored draft id must match ' + ID_PATTERN);
    }
    if (drafts.some(d => d.id === draftId)) throw new Error('Duplicate anchored draft id: ' + draftId);
    const draft = {
      id: draftId, scope: anchor.scope, from: anchor.id,
      anchorX: anchor.x, anchorY: anchor.y,
      x: freePoint.x, y: freePoint.y,
      connected: false, to: null, port: null, phase: 'dragging',
    };
    pushHistory();
    drafts.push(draft);
    return copyDraft(draft);
  }

  // Free-end moves are transient geometry: they do not push history, so
  // draft-layer undo restores the anchored draft rather than stepping
  // through every pointer move.
  function moveFreeEnd(id, x, y) {
    requireFinitePoint(x, y);
    const draft = drafts.find(d => d.id === id);
    if (!draft) return false;
    draft.x = x;
    draft.y = y;
    draft.phase = 'dragging';
    return true;
  }

  function endDrag(id) {
    const draft = drafts.find(d => d.id === id);
    if (!draft || draft.phase === 'dangling') return false;
    pushHistory();
    draft.phase = 'dangling';
    return true;
  }

  function discard(id) {
    const index = drafts.findIndex(d => d.id === id);
    if (index < 0) return false;
    pushHistory();
    drafts.splice(index, 1);
    return true;
  }

  // Escape / cancel / pointer blur: remove only draft state. The graph
  // snapshot was never mutated, so the original connection state is
  // restored exactly by construction.
  function cancel(reason = 'cancel') {
    const cancelled = drafts.length > 0;
    if (cancelled) {
      pushHistory();
      drafts = [];
    }
    armed = false;
    return { cancelled, restored: true, reason };
  }

  // A scope switch drops a draft anchored in another scope and disarms.
  function switchScope(scope) {
    const removed = drafts.some(d => d.scope !== scope);
    if (removed) {
      pushHistory();
      drafts = [];
    }
    armed = false;
    return removed;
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

  // Gate only: reads the draft and a fresh snapshot, mutates neither.
  // `authorized === false` models the host refusing the edit (locked,
  // live, busy); the DOM layer passes editable() here.
  function checkCommit(id, destination, snapshot, commitOptions = {}) {
    const draft = drafts.find(d => d.id === id);
    if (!draft) return { ok: false, reason: 'unknown-draft' };
    if (!isAnchoredDangling(draft)) return { ok: false, reason: 'not-dangling' };
    if (commitOptions.authorized === false) return { ok: false, reason: 'unauthorized' };
    if (!destination || typeof destination !== 'object') return { ok: false, reason: 'no-endpoints' };
    const to = destination.to ?? destination.id;
    if (typeof to !== 'string' || !to) return { ok: false, reason: 'no-endpoints' };
    return validateDraftConversion(
      { connected: false },
      { from: draft.from, to, port: destination.port ?? 0 },
      snapshot,
    );
  }

  // Gated removal: on refusal nothing changes and the draft stays
  // dangling; on success the draft is removed undoably. The returned
  // plan is for the host's validated edit path only — this store never
  // creates a link itself.
  function commit(id, destination, snapshot, commitOptions = {}) {
    const gate = checkCommit(id, destination, snapshot, commitOptions);
    if (!gate.ok) return gate;
    const draft = drafts.find(d => d.id === id);
    pushHistory();
    drafts = drafts.filter(d => d.id !== id);
    return { ...gate, scope: draft.scope, draft: copyDraft(draft) };
  }

  return {
    arm, disarm, isArmed, begin, moveFreeEnd, endDrag, discard,
    cancel, blur: () => cancel('blur'), switchScope,
    undo, redo, canUndo: () => undoStack.length > 0,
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
      armed = false;
      return removed;
    },
    checkCommit, commit,
  };
}

// --- DOM layer ---------------------------------------------------------------
// Capture-phase handlers are registered ONLY while armed and are removed
// by the arm-session AbortController on disarm, blur, cancel or dispose.
// The layer renders a dashed `wirePath` preview from the anchor to the
// free end plus a status pill. It never calls a graph edit, never writes
// to a snapshot, and never touches audio, mutes, permissions or scenes.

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

function portEndpoint(portEl) {
  const card = portEl?.closest?.('.fx-card');
  if (!card || !card.dataset?.scope || !card.dataset?.fxKey) return null;
  const scope = card.dataset.scope;
  if (!card.dataset.fxKey.startsWith(scope + '/')) return null;
  return { scope, id: card.dataset.fxKey.slice(scope.length + 1), el: portEl };
}

export function mountAnchoredDraftLayer(board, options = {}) {
  if (!board || typeof board.addEventListener !== 'function') {
    throw new TypeError('mountAnchoredDraftLayer requires a board element');
  }
  if (typeof document === 'undefined') {
    throw new Error('mountAnchoredDraftLayer requires a DOM');
  }
  const store = options.store ?? createAnchoredDraftStore();
  const zh = Boolean(options.zh);
  const editable = typeof options.editable === 'function' ? options.editable : () => true;
  const anchorOf = typeof options.anchor === 'function' ? options.anchor : null;
  const getSnapshot = typeof options.getSnapshot === 'function' ? options.getSnapshot : null;
  const onCommit = typeof options.onCommit === 'function' ? options.onCommit : null;
  const onStateChange = typeof options.onStateChange === 'function' ? options.onStateChange : null;
  const lifetime = new AbortController();
  const doc = typeof board.ownerDocument === 'object' && board.ownerDocument
    ? board.ownerDocument : document;
  const layer = doc.createElement('div');
  layer.className = 'fw-anchored-draft-layer';
  layer.style.cssText = 'position:absolute;inset:0;overflow:visible;pointer-events:none;z-index:6';
  layer.hidden = true;
  board.append(layer);

  let session = null; // AbortController for the current armed session
  let dragId = null;
  let hover = null; // {scope, id, port} input port under the free end
  let lastReason = null;
  let disposed = false;

  const tr = (cn, en) => zh ? cn : en;

  function activeDraft() { return store.list()[0]; }

  function render() {
    layer.replaceChildren();
    const draft = activeDraft();
    if (!store.isArmed() && !draft) { layer.hidden = true; return; }
    layer.hidden = false;

    let text = null;
    let hint = null;
    if (draft) {
      const status = anchoredDraftStatus(draft, zh);
      text = status.text;
      if (lastReason) text += ' · ' + anchoredDraftReasonText(lastReason, zh);
      hint = status.hint;
      const path = doc.createElementNS('http://www.w3.org/2000/svg', 'path');
      path.classList.add('fw-anchored-draft-preview');
      path.setAttribute('d', wirePath({ x: draft.anchorX, y: draft.anchorY }, { x: draft.x, y: draft.y }));
      path.setAttribute('fill', 'none');
      path.setAttribute('stroke', '#c98a00');
      path.setAttribute('stroke-width', '2');
      path.setAttribute('stroke-dasharray', '6 4');
      path.setAttribute('aria-hidden', 'true');
      layer.append(path);
      const anchorDot = doc.createElement('div');
      anchorDot.className = 'fw-anchored-draft-anchor';
      anchorDot.dataset.scope = draft.scope;
      anchorDot.dataset.from = draft.from;
      anchorDot.setAttribute('aria-hidden', 'true');
      anchorDot.style.cssText = 'position:absolute;width:12px;height:12px;left:' + draft.anchorX +
        'px;top:' + draft.anchorY + 'px;transform:translate(-50%,-50%);border:2px solid #c98a00;' +
        'border-radius:50%;background:#fff;pointer-events:none';
      layer.append(anchorDot);
      const handle = doc.createElement('div');
      handle.className = 'fw-anchored-draft-handle';
      handle.dataset.draftId = draft.id;
      handle.dataset.dangling = 'true';
      handle.setAttribute('role', 'button');
      handle.setAttribute('tabindex', '0');
      handle.setAttribute('aria-label', text);
      handle.title = text;
      handle.style.cssText = 'position:absolute;width:14px;height:14px;left:' + draft.x +
        'px;top:' + draft.y + 'px;transform:translate(-50%,-50%);border:2px dashed #c98a00;' +
        'border-radius:50%;background:rgba(255,255,255,.25);box-shadow:0 0 0 2px rgba(201,138,0,.35);' +
        'cursor:grab;pointer-events:auto';
      const tag = doc.createElement('span');
      tag.className = 'fw-anchored-draft-tag';
      tag.textContent = zh ? '已锚定，未连接' : 'Anchored, not connected';
      tag.style.cssText = 'position:absolute;left:50%;top:100%;transform:translateX(-50%);' +
        'margin-top:3px;font-size:10px;line-height:1.4;color:#7a5200;background:rgba(255,255,255,.88);' +
        'padding:1px 4px;border:1px dashed #c98a00;border-radius:3px;white-space:nowrap;pointer-events:none';
      handle.append(tag);
      layer.append(handle);
    } else if (store.isArmed()) {
      text = tr('已武装锚定草稿 — 从输出端口拖动', 'Anchored draft armed — drag from an output port');
      hint = tr('按 Esc 取消', 'Press Esc to cancel');
    }
    if (!text) { layer.hidden = true; return; }
    const status = doc.createElement('div');
    status.className = 'fw-anchored-draft-status';
    status.setAttribute('role', 'status');
    status.style.cssText = 'position:absolute;left:8px;top:8px;pointer-events:none;display:flex;' +
      'gap:8px;align-items:center;background:rgba(255,255,255,.92);border:1px dashed #c98a00;' +
      'border-radius:4px;padding:4px 6px;font-size:12px;color:#5c4300;max-width:calc(100% - 16px)';
    const label = doc.createElement('span');
    label.textContent = text + (hint && !lastReason ? ' · ' + hint : '');
    status.append(label);
    if (store.isArmed() || draft) {
      const cancelButton = doc.createElement('button');
      cancelButton.type = 'button';
      cancelButton.className = 'fw-anchored-draft-cancel';
      cancelButton.textContent = tr('取消', 'Cancel');
      cancelButton.style.cssText = 'pointer-events:auto;font:inherit;cursor:pointer;border:1px solid #c98a00;' +
        'border-radius:3px;background:#fff;color:#5c4300;padding:0 6px';
      cancelButton.addEventListener('click', event => {
        event.stopPropagation();
        cancelDraft('cancel');
      }, { signal: lifetime.signal });
      status.append(cancelButton);
    }
    layer.append(status);
  }

  function pickInputPort(event) {
    const fromPoint = typeof doc.elementFromPoint === 'function'
      ? doc.elementFromPoint(event.clientX, event.clientY) : null;
    const el = fromPoint ?? event.target;
    const port = el?.closest?.('.fx-port');
    if (!port || port.dataset?.port === 'out') return null;
    const endpoint = portEndpoint(port);
    if (!endpoint) return null;
    return { scope: endpoint.scope, id: endpoint.id, port: port.dataset.port === 'b' ? 1 : 0 };
  }

  function endActiveDrag() {
    if (dragId && store.has(dragId)) {
      store.endDrag(dragId);
      const draft = store.get(dragId);
      if (draft && hover && hover.scope === draft.scope) {
        const gate = store.checkCommit(dragId, { to: hover.id, port: hover.port },
          getSnapshot?.(draft.scope), { authorized: editable() });
        if (gate.ok) {
          if (onCommit && onCommit({ scope: draft.scope, from: gate.from, to: gate.to, port: gate.port }) === false) {
            lastReason = 'host-refused';
          } else {
            store.discard(dragId);
            lastReason = null;
            disarm();
          }
        } else {
          lastReason = gate.reason;
        }
      }
    }
    dragId = null;
    hover = null;
    render();
  }

  function cancelDraft(reason = 'cancel') {
    store.cancel(reason);
    lastReason = null;
    dragId = null;
    hover = null;
    disarm();
    render();
  }

  function onPointerDown(event) {
    if (event.button !== 0 || dragId) return;
    if (!editable()) { disarm(); return; }
    // Re-grab the free end of an existing dangling draft.
    const handleEl = event.target?.closest?.('.fw-anchored-draft-handle');
    if (handleEl) {
      const draft = store.get(handleEl.dataset.draftId);
      if (!draft) return;
      event.preventDefault();
      event.stopPropagation();
      dragId = draft.id;
      lastReason = null;
      try { board.setPointerCapture(event.pointerId); } catch { /* best-effort */ }
      render();
      return;
    }
    const port = event.target?.closest?.('.fx-port[data-port="out"]');
    if (!port) return; // Not an output port: normal selection / cable drag proceeds.
    const endpoint = portEndpoint(port);
    if (!endpoint || store.count() > 0) {
      if (store.count() > 0) lastReason = 'already-anchored';
      render();
      return;
    }
    const point = draftBoardPoint(board, event);
    if (!point || !anchorOf) return;
    const anchorPoint = anchorOf(endpoint.scope, endpoint.id, true, 0);
    if (!anchorPoint || !Number.isFinite(anchorPoint.x) || !Number.isFinite(anchorPoint.y)) return;
    let draft;
    try {
      draft = store.begin(
        { scope: endpoint.scope, id: endpoint.id, x: anchorPoint.x, y: anchorPoint.y },
        point,
      );
    } catch { return; }
    event.preventDefault();
    event.stopPropagation();
    lastReason = null;
    dragId = draft.id;
    try { board.setPointerCapture(event.pointerId); } catch { /* best-effort */ }
    render();
  }

  function onPointerMove(event) {
    if (!dragId || !store.has(dragId)) return;
    const point = draftBoardPoint(board, event);
    if (!point) return;
    store.moveFreeEnd(dragId, point.x, point.y);
    hover = pickInputPort(event);
    render();
  }

  function onPointerUp(event) {
    if (dragId) endActiveDrag();
  }

  function onKeyDown(event) {
    if (event.target?.closest?.(FIELD)) return;
    if (event.key === 'Escape') {
      event.preventDefault();
      event.stopPropagation();
      cancelDraft('cancel');
      return;
    }
    const mod = event.ctrlKey || event.metaKey;
    const code = String(event.key).toLowerCase();
    if (mod && code === 'z' && !event.shiftKey) {
      event.preventDefault();
      if (store.undo()) { lastReason = null; render(); }
    } else if ((mod && event.shiftKey && code === 'z') || (mod && code === 'y')) {
      event.preventDefault();
      if (store.redo()) { lastReason = null; render(); }
    } else if ((code === 'delete' || code === 'backspace') && editable() && !event.repeat) {
      const draft = activeDraft();
      if (draft) { event.preventDefault(); store.discard(draft.id); lastReason = null; render(); }
    }
  }

  function arm() {
    if (disposed) return false;
    if (store.isArmed()) return true;
    if (!editable()) return false;
    store.arm();
    lastReason = null;
    session = new AbortController();
    const on = (target, type, fn, options = {}) =>
      target.addEventListener(type, fn, { ...options, capture: true, signal: session.signal });
    on(board, 'pointerdown', onPointerDown);
    on(board, 'pointermove', onPointerMove);
    on(board, 'pointerup', onPointerUp);
    on(board, 'pointercancel', onPointerUp);
    on(board, 'lostpointercapture', onPointerUp);
    // Escape / draft undo must work whichever control holds focus (the
    // toolbar button keeps focus after arming), so listen at document
    // capture too; stopPropagation keeps the board handler single-fire.
    on(board, 'keydown', onKeyDown);
    on(doc, 'keydown', onKeyDown);
    const win = typeof globalThis.window === 'object' && globalThis.window
      ? globalThis.window : null;
    if (win && typeof win.addEventListener === 'function') {
      win.addEventListener('blur', () => cancelDraft('blur'), { capture: true, signal: session.signal });
    }
    render();
    onStateChange?.();
    return true;
  }

  function disarm() {
    session?.abort();
    session = null;
    store.disarm();
    dragId = null;
    hover = null;
    render();
    onStateChange?.();
  }

  function dispose() {
    if (disposed) return;
    disposed = true;
    session?.abort();
    session = null;
    store.clear();
    layer.remove();
  }

  render();
  return {
    layer, store, render, arm, disarm,
    toggle() { return store.isArmed() ? (disarm(), false) : arm(); },
    armed: () => store.isArmed(),
    cancel: cancelDraft,
    blur: () => cancelDraft('blur'),
    switchScope(scope) {
      const removed = store.switchScope(scope);
      // The store disarmed itself; tear down the armed-session handlers too.
      session?.abort();
      session = null;
      dragId = null;
      hover = null;
      lastReason = null;
      render();
      onStateChange?.();
      return removed;
    },
    dispose,
  };
}

// Visible toolbar entry. The host (graph-tools) owns the .graph-tools
// container; this helper only creates the button and its toggle wiring.
// 工具栏入口：仅创建按钮与切换接线；不注册快捷键。
export function anchoredDraftButton(options = {}) {
  const inert = () => ({ button: null, dispose() {} });
  const viewport = options.viewport;
  if (!viewport || typeof viewport.closest !== 'function') return inert();
  const workspace = viewport.closest('.graph-workspace');
  const tools = workspace && typeof workspace.querySelector === 'function'
    ? workspace.querySelector('.graph-tools') : null;
  const doc = viewport.ownerDocument || (typeof document !== 'undefined' ? document : null);
  if (!tools || !doc || typeof doc.createElement !== 'function') return inert();

  const zh = Boolean(options.zh);
  const label = zh ? '锚定草稿' : 'Anchored draft';
  const button = doc.createElement('button');
  button.type = 'button';
  button.className = 'tool fx-anchored-draft-button';
  button.dataset.anchoredDraft = '';
  button.textContent = label;
  button.title = zh ? '从输出端口锚定一条未连接草稿（会话内视觉暂存）'
    : 'Anchor a not-yet-connected draft from an output port (session-only staging)';
  button.setAttribute('aria-label', label);
  button.setAttribute('aria-pressed', 'false');
  // Before the non-shrinking .actions cluster (zoom controls), so the
  // entry stays inside a narrow viewport instead of overflowing past it.
  const actions = typeof tools.querySelector === 'function' ? tools.querySelector('.actions') : null;
  if (actions && actions.parentNode === tools) actions.parentNode.insertBefore(button, actions);
  else tools.append(button);

  const lifetime = new AbortController();
  const sync = () => button.setAttribute('aria-pressed', String(Boolean(options.isArmed?.())));
  button.addEventListener('click', event => {
    event.stopPropagation();
    options.onToggle?.();
    sync();
  }, { signal: lifetime.signal });
  return {
    button,
    sync,
    dispose() {
      lifetime.abort();
      button.remove();
    },
  };
}
