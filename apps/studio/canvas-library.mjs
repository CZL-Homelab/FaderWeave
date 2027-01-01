// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { ALIASES, GROUPS } from './patch-menu.mjs';
import { icon } from '../console/ui.mjs';

// Interaction references reviewed against ComfyUI_frontend contributors
// f139c90ddbb00255dc312dc386aeea0af560311e (GPL-3.0-only)
// src/components/sidebar/tabs/NodeLibrarySidebarTab.vue
//   search input lines 116-126, leaf draggable / sidebar_drag lines 426-434,
//   category section headers, GroupBy / SortBy controls.
// Original DOM code. No upstream source copied. Deliberately not copied:
// GroupBy / SortBy dropdowns (catalog order is preserved within fixed
// categories), the upstream sidebar drag ghost and its multi-view drop
// targets, and any network / marketplace behaviour. This panel is a local,
// persistent dock beside the canvas host: it is a flex sibling of the host
// in a row wrapper, never an overlay over the board, so it cannot cover
// canvas controls. It only ever issues the same draft `add` used by the
// background search menu, always detached.
export const LIBRARY_DRAG_TYPE = 'application/x-faderweave-node';
const collapsedKey = 'fw.canvas.library.collapsed.v1';

// Collapsed by default: the dock starts as a narrow toggle rail, and a
// stored 'false' restores an expanded panel.
function readCollapsed() {
  try { return localStorage.getItem(collapsedKey) !== 'false'; } catch { return true; }
}
function writeCollapsed(value) {
  try { localStorage.setItem(collapsedKey, String(value)); } catch { /* Private browsing. */ }
}

// Group candidates by first appearance, keeping catalog order, exactly as
// the background search menu groups them.
export function libraryGroups() {
  const grouped = new Map();
  for (const [kind, def] of Object.entries(catalog)) {
    const key = def.group ?? 'utility';
    if (!grouped.has(key)) grouped.set(key, []);
    grouped.get(key).push({ kind, def });
  }
  return [...grouped].map(([group, entries]) => ({ group, entries }));
}

export function libraryGroupLabel(group, zh) {
  const meta = GROUPS[group];
  return meta ? (zh ? meta[0] : meta[1]) : group;
}

export function libraryFindText(kind) {
  const def = catalog[kind];
  if (!def) return '';
  const meta = GROUPS[def.group ?? 'utility'];
  return [kind, ...def.label, ...def.hint, ...(ALIASES[kind] ?? []), ...(meta ?? [def.group ?? 'utility'])]
    .join(' ').toLowerCase();
}

// Filtered groups for a query: entries keep catalog order, groups with no
// visible entry drop out. A blank query returns every group unchanged.
export function filterLibrary(query) {
  const q = String(query ?? '').trim().toLowerCase();
  const groups = libraryGroups().map(({ group, entries }) => ({
    group,
    entries: q ? entries.filter(({ kind }) => libraryFindText(kind).includes(q)) : entries
  }));
  return groups.filter(({ entries }) => entries.length);
}

// A drop payload carries only a kind. Anything else, and any kind the
// catalog does not know, is rejected so the graph stays untouched.
export function parseLibraryDrop(dataTransfer) {
  const kind = dataTransfer?.getData?.(LIBRARY_DRAG_TYPE);
  return typeof kind === 'string' && Object.hasOwn(catalog, kind) ? kind : null;
}

let sequence = 0;

export function canvasLibrary({ viewport, board, zh, editable, add } = {}) {
  const inert = () => ({ dispose() {} });
  if (!viewport || !board || typeof add !== 'function' ||
      typeof viewport.ownerDocument?.createElement !== 'function') return inert();
  const doc = viewport.ownerDocument;
  const host = viewport.parentElement;
  if (!host || typeof host.append !== 'function') return inert();
  // Dock, never overlay: wrap the host and this panel in one flex row.
  // The host stays viewport.parentElement, so every existing lookup through
  // it (tools, route, toast, minimap) is unchanged; only its parent gains
  // the wrapper. A parented host needs insertBefore to keep the wrapper in
  // the host's exact grid slot; a detached host is wrapped in place.
  const parent = host.parentElement;
  // The host class is load-bearing for the minimap/toolbox even when the
  // dock itself cannot mount (e.g. a DOM shim without insertBefore).
  if (!host.classList.contains('canvas-map-host')) host.classList.add('canvas-map-host');
  // Without a parent container there is no slot to dock into; never move
  // the host (which may be the document body itself) into the wrapper.
  if (!parent || typeof parent.insertBefore !== 'function') return inert();
  const dock = doc.createElement('div');
  dock.className = 'fx-library-dock';
  const tr = (cn, en) => zh ? cn : en;
  const canEdit = typeof editable === 'function' ? editable : () => true;
  const lifetime = new AbortController();
  const on = (target, type, fn, options) => target.addEventListener(type, fn, { ...options, signal: lifetime.signal });
  const id = 'fx-library-' + (++sequence);

  const root = doc.createElement('aside');
  root.className = 'fx-library';
  root.setAttribute('aria-label', tr('节点库','Node library'));
  const collapsedInitially = readCollapsed();
  root.dataset.collapsed = String(collapsedInitially);
  const toggle = doc.createElement('button');
  toggle.type = 'button';
  toggle.className = 'fx-library-toggle';
  toggle.setAttribute('aria-controls', id + '-body');
  toggle.setAttribute('aria-expanded', String(!collapsedInitially));
  toggle.innerHTML = icon('layers', 16);
  toggle.append(doc.createTextNode(tr('节点库','Node library')));
  const body = doc.createElement('div');
  body.className = 'fx-library-body';
  body.id = id + '-body';
  body.hidden = collapsedInitially;
  const search = doc.createElement('input');
  search.type = 'search';
  search.className = 'fx-library-search';
  search.placeholder = tr('搜索节点…','Search nodes…');
  search.setAttribute('aria-label', search.placeholder);
  search.setAttribute('role', 'combobox');
  search.setAttribute('aria-autocomplete', 'list');
  search.setAttribute('aria-expanded', 'true');
  search.setAttribute('aria-controls', id + '-list');
  const list = doc.createElement('div');
  list.className = 'fx-library-list';
  list.id = id + '-list';
  list.setAttribute('role', 'listbox');
  list.setAttribute('aria-label', search.placeholder);
  const empty = doc.createElement('p');
  empty.className = 'fx-library-empty';
  empty.textContent = tr('没有匹配的节点','No matching nodes');
  empty.hidden = true;
  body.append(search, list, empty);
  root.append(toggle, body);
  // Place the dock in the host's slot first, then move the host into it:
  // insertBefore needs the host still parented as its reference node.
  // Panel first (left dock), then the host: both are flex children of the
  // dock, so the panel takes layout space instead of pointer space.
  if (parent) parent.insertBefore(dock, host);
  dock.append(root, host);

  const sections = [];
  for (const { group, entries } of libraryGroups()) {
    const header = doc.createElement('div');
    header.className = 'fx-library-group';
    header.textContent = libraryGroupLabel(group, zh);
    list.append(header); // Header first, then its entries: no insertBefore needed.
    const buttons = [];
    for (const { kind, def } of entries) {
      const el = doc.createElement('button');
      el.type = 'button';
      el.className = 'fx-library-entry';
      el.dataset.kind = kind;
      el.draggable = true;
      el.id = id + '-entry-' + kind;
      el.setAttribute('role', 'option');
      el.setAttribute('aria-selected', 'false');
      el.title = tr(...def.hint);
      el.dataset.find = libraryFindText(kind);
      el.innerHTML = icon('plus', 16);
      el.append(doc.createTextNode(tr(...def.label)));
      on(el, 'click', event => activate(kind, event));
      on(el, 'dragstart', event => {
        if (!canEdit()) { event.preventDefault(); return; }
        event.dataTransfer.effectAllowed = 'copy';
        event.dataTransfer.setData(LIBRARY_DRAG_TYPE, kind);
      });
      on(el, 'dragend', () => { /* A cancelled drag fires no drop; nothing to undo. */ });
      list.append(el);
      buttons.push(el);
    }
    sections.push({ header, buttons });
  }

  const visible = [];
  let index = -1;
  const select = next => {
    if (next === index) return;
    if (index >= 0 && visible[index]) visible[index].setAttribute('aria-selected', 'false');
    index = next;
    if (index < 0) { search.removeAttribute('aria-activedescendant'); return; }
    const el = visible[index];
    el.setAttribute('aria-selected', 'true');
    search.setAttribute('aria-activedescendant', el.id);
  };
  function apply() {
    select(-1);
    const q = search.value.trim().toLowerCase();
    visible.length = 0;
    for (const { header, buttons } of sections) {
      const start = visible.length;
      for (const el of buttons) {
        el.hidden = q ? !el.dataset.find.includes(q) : false;
        if (!el.hidden) visible.push(el);
      }
      header.hidden = visible.length === start;
    }
    empty.hidden = visible.length > 0;
  }
  function center() {
    const r = viewport.getBoundingClientRect();
    return { clientX: r.left + viewport.clientWidth / 2, clientY: r.top + viewport.clientHeight / 2 };
  }
  function activate(kind, source) {
    if (!canEdit() || !Object.hasOwn(catalog, kind)) return;
    add(kind, source && source.clientX !== undefined ? source : center());
  }
  function addActive() {
    const el = index >= 0 ? visible[index] : visible[0];
    if (el) activate(el.dataset.kind, center());
  }

  on(search, 'input', apply);
  on(search, 'blur', () => select(-1));
  on(root, 'keydown', event => {
    if (event.defaultPrevented || event.isComposing || event.keyCode === 229) return;
    if (event.key === 'F8') return; // Studio's emergency stop owns F8.
    if (event.target !== search) return;
    event.stopPropagation();
    if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
      event.preventDefault();
      if (!visible.length) return;
      const step = event.key === 'ArrowDown' ? 1 : -1;
      const next = index < 0 ? (step > 0 ? 0 : visible.length - 1)
        : Math.min(visible.length - 1, Math.max(0, index + step));
      select(next);
      visible[next].scrollIntoView?.({ block: 'nearest' });
      return;
    }
    if (event.key === 'Home' || event.key === 'End') {
      event.preventDefault();
      if (visible.length) select(event.key === 'Home' ? 0 : visible.length - 1);
      return;
    }
    if (event.key === 'Enter') { event.preventDefault(); addActive(); return; }
    if (event.key === 'Escape') {
      event.preventDefault();
      if (search.value) { search.value = ''; apply(); return; }
      viewport.focus({ preventScroll: true });
    }
  });
  toggle.onclick = () => {
    const open = toggle.getAttribute('aria-expanded') !== 'true';
    toggle.setAttribute('aria-expanded', String(open));
    body.hidden = !open;
    root.dataset.collapsed = String(!open);
    writeCollapsed(!open);
    if (open) search.focus({ preventScroll: true });
  };
  // Drops only ever land on the canvas viewport itself. The panel is a
  // dock sibling of the host, so dropping on the panel, a card header
  // control outside the viewport, or anywhere else never reaches this
  // handler and is a no-op.
  on(viewport, 'dragover', event => {
    if (!event.dataTransfer?.types?.includes(LIBRARY_DRAG_TYPE)) return;
    event.preventDefault();
    event.dataTransfer.dropEffect = 'copy';
  });
  on(viewport, 'drop', event => {
    const kind = parseLibraryDrop(event.dataTransfer);
    if (!kind || !canEdit()) return;
    event.preventDefault();
    add(kind, event);
  });
  apply();
  let disposed = false;
  return {
    el: root,
    dock,
    search,
    dispose() {
      if (disposed) return;
      disposed = true;
      lifetime.abort();
      root.remove();
      // Unwrap exactly once: restore the host to the parent it had before
      // mounting, in the slot the dock occupied, then drop the wrapper.
      if (host.parentElement === dock) {
        const dockParent = dock.parentElement;
        if (dockParent && typeof dockParent.insertBefore === 'function')
          dockParent.insertBefore(host, dock);
        else if (dockParent) host.remove();
      }
      dock.remove();
    }
  };
}
