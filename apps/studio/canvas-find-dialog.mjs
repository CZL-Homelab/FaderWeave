// SPDX-License-Identifier: AGPL-3.0-only
// Find / locate existing canvas nodes. DOM only: this module renders a
// bounded find panel and turns keyboard input into the pure
// canvas-find-nodes state machine. It never calls patchMenu, the node
// library, a command, an edit, a layout record or any undo/history path,
// and it never creates a node. The only effect of a successful commit is
// the caller's `onLocate(key)`, which the mount implements with its
// existing `reveal(key)` (select + fit + focus, no index).
//
// The panel is a normal-flow block inserted directly after the canvas
// toolbar, like the node library dock takes layout space instead of
// overlaying the board: it never covers the assign or marquee controls,
// and its results scroll inside a bounded list. No global shortcut is
// registered here — the pinned ComfyUI f139c90 references in
// docs/canvas-verification.md and docs/canvas-parity-audit.md pin no
// find-existing-nodes shortcut, so the only entry point is the visible
// Find control. ArrowUp / ArrowDown / Enter / Escape are dialog-local.
//
// The snapshot is rebuilt on open and again at commit time (via the
// pure core, which re-resolves by id against the fresh snapshot), so a
// removed, re-kinded or newly hidden target commits as stale and
// navigates nowhere. Hidden descriptors never reach the list, locked
// ones are flagged and still only navigate.

import {
  createFindIndex,
  createFindState,
  handleKey,
  searchFindIndex,
} from './canvas-find-nodes.mjs';

let sequence = 0;

export function canvasFindDialog({ viewport, zh, getSnapshot, onLocate } = {}) {
  const inert = () => ({ dispose() {} });
  if (!viewport || typeof getSnapshot !== 'function' || typeof onLocate !== 'function' ||
      typeof viewport.ownerDocument?.createElement !== 'function') return inert();
  const doc = viewport.ownerDocument;
  const workspace = viewport.closest?.('.graph-workspace');
  const tools = workspace && typeof workspace.querySelector === 'function'
    ? workspace.querySelector('.graph-tools') : null;
  if (!tools || !tools.parentNode) return inert();

  const tr = (cn, en) => zh ? cn : en;
  const lifetime = new AbortController();
  const on = (target, type, fn, options) =>
    target.addEventListener(type, fn, { ...options, signal: lifetime.signal });
  const id = 'fx-find-' + (++sequence);

  // The stylesheet ships beside this module in the desktop asset table.
  // Load it through the module's own URL so the panel is styled in the
  // packaged host too, without an extra @import in studio.css.
  try {
    if (!doc.querySelector?.('link[href$="canvas-find-dialog.css"]')) {
      const link = doc.createElement('link');
      link.rel = 'stylesheet';
      link.href = new URL('./canvas-find-dialog.css', import.meta.url).href;
      doc.head?.append?.(link);
    }
  } catch { /* Styling is progressive: the panel stays usable unstyled. */ }

  const findLabel = tr('查找节点', 'Find node');
  const button = doc.createElement('button');
  button.type = 'button';
  button.className = 'tool fx-find-button';
  button.dataset.findNodes = '';
  button.textContent = findLabel;
  button.title = tr('查找现有节点', 'Find existing nodes');
  button.setAttribute('aria-label', findLabel);
  button.setAttribute('aria-expanded', 'false');
  button.setAttribute('aria-controls', id + '-panel');
  tools.append(button);

  const panel = doc.createElement('div');
  panel.className = 'fx-find-dialog';
  panel.id = id + '-panel';
  panel.hidden = true;
  panel.setAttribute('role', 'dialog');
  panel.setAttribute('aria-label', tr('查找现有节点', 'Find existing nodes'));

  const input = doc.createElement('input');
  input.type = 'search';
  input.className = 'fx-find-input';
  input.id = id + '-input';
  input.placeholder = tr('查找现有节点…', 'Find existing nodes…');
  input.setAttribute('aria-label', input.placeholder);
  input.setAttribute('role', 'combobox');
  input.setAttribute('aria-autocomplete', 'list');
  input.setAttribute('aria-expanded', 'true');
  input.setAttribute('aria-controls', id + '-list');

  const closeButton = doc.createElement('button');
  closeButton.type = 'button';
  closeButton.className = 'fx-find-close';
  closeButton.textContent = '×';
  closeButton.setAttribute('aria-label', tr('关闭查找', 'Close find'));

  const list = doc.createElement('div');
  list.className = 'fx-find-list';
  list.id = id + '-list';
  list.setAttribute('role', 'listbox');
  list.setAttribute('aria-label', input.placeholder);

  const empty = doc.createElement('p');
  empty.className = 'fx-find-empty';
  empty.textContent = tr('没有匹配的现有节点', 'No matching existing nodes');
  empty.hidden = true;

  const status = doc.createElement('p');
  status.className = 'fx-find-status';
  status.setAttribute('role', 'status');
  status.textContent = tr('输入名称、种类或别名', 'Type a name, kind or alias');

  const head = doc.createElement('div');
  head.className = 'fx-find-head';
  head.append(input, closeButton);
  panel.append(head, list, empty, status);
  // In normal flow, between the toolbar and the viewport: the panel
  // pushes the board down instead of painting over it.
  tools.parentNode.insertBefore(panel, tools.nextSibling);

  let openFlag = false;
  let savedScroll = null;
  let snapshot = [];
  let index = null;
  let results = [];
  let state = createFindState();

  function rebuild(query) {
    const next = getSnapshot?.();
    snapshot = Array.isArray(next) ? next : [];
    index = createFindIndex(snapshot);
    results = searchFindIndex(index, query).results;
    state = createFindState();
    render();
  }

  function render() {
    list.replaceChildren();
    const descriptors = new Map(snapshot.map(node => [node.id, node]));
    results.forEach((result, position) => {
      const node = descriptors.get(result.id);
      const option = doc.createElement('button');
      option.type = 'button';
      option.className = 'fx-find-option';
      option.id = id + '-opt-' + position;
      option.dataset.id = result.id;
      option.dataset.kind = result.kind;
      option.tabIndex = -1;
      option.setAttribute('role', 'option');
      option.setAttribute('aria-selected', String(position === state.activeIndex));
      const title = doc.createElement('strong');
      title.textContent = node?.title || result.kind;
      const detail = doc.createElement('small');
      detail.textContent = result.kind + ' · ' + result.id;
      option.append(title, detail);
      if (result.locked) {
        const locked = doc.createElement('span');
        locked.className = 'fx-find-locked';
        locked.textContent = tr('已锁定', 'Locked');
        option.append(locked);
      }
      on(option, 'click', () => {
        state = { ...state, activeIndex: position };
        commit();
      });
      list.append(option);
    });
    const active = results[state.activeIndex];
    if (active) input.setAttribute('aria-activedescendant', id + '-opt-' + state.activeIndex);
    else input.removeAttribute('aria-activedescendant');
    const query = input.value.trim();
    empty.hidden = results.length > 0 || !query;
    if (query && !results.length) status.textContent = '';
    else if (!query) status.textContent = tr('输入名称、种类或别名', 'Type a name, kind or alias');
  }

  function refreshActive() {
    [...list.children].forEach((option, position) => {
      option.setAttribute('aria-selected', String(position === state.activeIndex));
    });
    if (Number.isInteger(state.activeIndex) && state.activeIndex >= 0 && state.activeIndex < results.length) {
      input.setAttribute('aria-activedescendant', id + '-opt-' + state.activeIndex);
      list.children[state.activeIndex]?.scrollIntoView?.({ block: 'nearest' });
    } else {
      input.removeAttribute('aria-activedescendant');
    }
  }

  function close(restoreFocus = true) {
    if (!openFlag) return;
    openFlag = false;
    panel.hidden = true;
    button.setAttribute('aria-expanded', 'false');
    input.removeAttribute('aria-activedescendant');
    if (restoreFocus) {
      // The panel is in normal flow, so showing it shrinks the viewport
      // and the browser may clamp its scroll. A cancel restores the
      // exact scroll the user had; a locate leaves reveal's fit alone.
      if (savedScroll) {
        const restore = () => { viewport.scrollLeft = savedScroll.left; viewport.scrollTop = savedScroll.top; };
        restore();
        // Layout settles after the panel leaves the flow; re-apply once
        // on the next frame in case the browser clamps again there.
        if (!disposed && typeof doc.requestAnimationFrame === 'function') {
          const saved = savedScroll;
          doc.requestAnimationFrame(() => {
            if (!openFlag && !disposed) { viewport.scrollLeft = saved.left; viewport.scrollTop = saved.top; }
          });
        }
      }
      if (button.isConnected) button.focus({ preventScroll: true });
    }
    savedScroll = null;
  }

  function commit() {
    if (!openFlag) return;
    const nextSnapshot = getSnapshot?.();
    const fresh = Array.isArray(nextSnapshot) ? nextSnapshot : [];
    const next = handleKey(state, 'Enter', results, fresh);
    if (!next.done || !next.action) return;
    if (next.action.type === 'locate') {
      // Reveal focuses the card itself; closing first keeps that focus.
      if (onLocate(next.action.id)) { close(false); return; }
    }
    // Stale (or a reveal that no longer resolves): navigate nowhere,
    // stay open, and re-search against the fresh snapshot.
    state = next;
    status.textContent = tr('已失效 · 该节点已移除、类型已更改或已隐藏', 'Stale · the node was removed, re-kinded or hidden');
    rebuild(input.value);
    status.textContent = tr('已失效 · 该节点已移除、类型已更改或已隐藏', 'Stale · the node was removed, re-kinded or hidden');
    input.focus({ preventScroll: true });
  }

  function open() {
    if (openFlag) { input.focus({ preventScroll: true }); return; }
    openFlag = true;
    savedScroll = { left: viewport.scrollLeft, top: viewport.scrollTop };
    panel.hidden = false;
    button.setAttribute('aria-expanded', 'true');
    input.value = '';
    status.textContent = tr('输入名称、种类或别名', 'Type a name, kind or alias');
    rebuild('');
    input.focus({ preventScroll: true });
  }

  on(button, 'click', () => { openFlag ? close() : open(); });
  on(closeButton, 'click', () => close());
  on(input, 'input', () => {
    status.textContent = '';
    rebuild(input.value);
  });
  on(input, 'keydown', event => {
    if (event.key === 'F8') return; // The host emergency stop owns F8.
    if (event.isComposing || event.keyCode === 229) return;
    if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
      event.preventDefault();
      state = handleKey(state, event.key, results);
      refreshActive();
      return;
    }
    if (event.key === 'Enter') {
      // Enter only commits an active result; with none the pure core is
      // a no-op, so typing alone never navigates.
      if (Number.isInteger(state.activeIndex) && state.activeIndex >= 0 && state.activeIndex < results.length) {
        event.preventDefault();
        commit();
      }
      return;
    }
    if (event.key === 'Escape') {
      event.preventDefault();
      state = handleKey(state, 'Escape', results);
      close();
    }
  });

  let disposed = false;
  return {
    button,
    panel,
    input,
    open,
    close,
    dispose() {
      if (disposed) return;
      disposed = true;
      lifetime.abort();
      openFlag = false;
      panel.remove();
      button.remove();
    }
  };
}
