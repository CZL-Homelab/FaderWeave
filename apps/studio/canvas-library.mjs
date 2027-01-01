// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { ALIASES, GROUPS } from './patch-menu.mjs';
import { icon } from '../console/ui.mjs';

// Interaction references reviewed against ComfyUI_frontend contributors
// f139c90ddbb00255dc312dc386aeea0af560311e (GPL-3.0-only)
// src/components/sidebar/tabs/NodeLibrarySidebarTab.vue
//   search input lines 116-126, leaf draggable / sidebar_drag lines 426-434,
//   category section headers, GroupBy / SortBy controls.
// Original DOM code. No upstream source copied. Upstream offers grouping
// by category / module / source and sorting by original order /
// alphabetical, defaulting to category + original and persisting both in
// localStorage. The local catalog has no python_module or node source, so
// module / source grouping would collapse to one bucket and is omitted;
// the local modes are category + flat grouping and catalog + name
// sorting, shown as labelled <select> controls instead of popovers.
// Deliberately not copied: the upstream sidebar drag ghost and its
// multi-view drop targets, and any network / marketplace behaviour. This
// panel is a local, persistent dock beside the canvas host: it is a flex
// sibling of the host in a row wrapper, never an overlay over the board,
// so it cannot cover canvas controls. It only ever issues the same draft
// `add` used by the background search menu, always detached.
export const LIBRARY_DRAG_TYPE = 'application/x-faderweave-node';
const collapsedKey = 'fw.canvas.library.collapsed.v1';

export const LIBRARY_GROUP_MODES = ['category', 'flat'];
export const LIBRARY_SORT_MODES = ['catalog', 'name'];
export const DEFAULT_LIBRARY_GROUP_MODE = 'category';
export const DEFAULT_LIBRARY_SORT_MODE = 'catalog';
export const LIBRARY_PREFERENCES_KEY = 'fw.canvas.library.view.v1';
const isGroupMode = value => LIBRARY_GROUP_MODES.includes(value);
const isSortMode = value => LIBRARY_SORT_MODES.includes(value);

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

// Group / sort preferences are view state only: they never touch audio,
// undo or saved scenes. Unknown or missing values fall back to the
// defaults, so a stale or hand-edited stored preference cannot break the
// panel. Storage access is guarded like the collapsed flag, and the
// parse / serialize helpers are pure for tests.
export function normalizeLibraryPreferences(value) {
  const source = value && typeof value === 'object' ? value : {};
  return {
    groupMode: isGroupMode(source.groupMode) ? source.groupMode : DEFAULT_LIBRARY_GROUP_MODE,
    sortMode: isSortMode(source.sortMode) ? source.sortMode : DEFAULT_LIBRARY_SORT_MODE
  };
}
export function parseLibraryPreferences(raw) {
  if (typeof raw !== 'string' || !raw) return normalizeLibraryPreferences(null);
  try { return normalizeLibraryPreferences(JSON.parse(raw)); } catch { return normalizeLibraryPreferences(null); }
}
export function serializeLibraryPreferences(value) {
  const { groupMode, sortMode } = normalizeLibraryPreferences(value);
  return JSON.stringify({ groupMode, sortMode });
}
export function readLibraryPreferences(storage) {
  try {
    const store = storage ?? globalThis.localStorage;
    return parseLibraryPreferences(store?.getItem?.(LIBRARY_PREFERENCES_KEY));
  } catch { return normalizeLibraryPreferences(null); }
}
export function writeLibraryPreferences(storage, value) {
  try {
    const store = storage ?? globalThis.localStorage;
    store?.setItem?.(LIBRARY_PREFERENCES_KEY, serializeLibraryPreferences(value));
    return true;
  } catch { return false; } // Private browsing.
}

// The label shown for an entry in the active language: zh uses label[0],
// en uses label[1], mirroring how entries are rendered. Falls back to the
// kind for a malformed definition.
export function libraryEntryLabel(entry, zh) {
  const label = entry?.def?.label;
  const value = zh ? label?.[0] : label?.[1];
  return typeof value === 'string' && value ? value : entry?.kind ?? '';
}

// Copy of entries in catalog order, or a stable sort by displayed label
// when sortMode is 'name'. Array#sort is stable, so equal labels keep
// catalog order. Unknown modes keep catalog order.
export function sortLibraryEntries(entries, sortMode, zh = false) {
  const list = Array.isArray(entries) ? [...entries] : [];
  if (sortMode !== 'name') return list;
  return list.sort((a, b) => libraryEntryLabel(a, zh)
    .localeCompare(libraryEntryLabel(b, zh), zh ? 'zh-Hans-CN' : 'en'));
}

// Filter, group and sort in one pass. 'category' keeps first-appearance
// group order and sorts within each group only; 'flat' returns one group
// with group null (no section headers) sorted across every entry. The
// default (category + catalog) reproduces filterLibrary exactly, using
// the same find-text matching and empty-group dropping.
export function organizeLibrary(query, groupMode = DEFAULT_LIBRARY_GROUP_MODE,
  sortMode = DEFAULT_LIBRARY_SORT_MODE, zh = false) {
  const mode = isGroupMode(groupMode) ? groupMode : DEFAULT_LIBRARY_GROUP_MODE;
  const sort = isSortMode(sortMode) ? sortMode : DEFAULT_LIBRARY_SORT_MODE;
  const q = String(query ?? '').trim().toLowerCase();
  const matches = entries => q ? entries.filter(({ kind }) => libraryFindText(kind).includes(q)) : entries;
  if (mode === 'flat') {
    const entries = sortLibraryEntries(
      libraryGroups().flatMap(({ entries }) => matches(entries)), sort, zh);
    return entries.length ? [{ group: null, entries }] : [];
  }
  return libraryGroups()
    .map(({ group, entries }) => ({ group, entries: sortLibraryEntries(matches(entries), sort, zh) }))
    .filter(({ entries }) => entries.length);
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
  // GroupBy / SortBy as labelled selects in the body flow, above the list.
  // They are restored from localStorage on mount and re-applied on
  // remount; changing one only re-renders the list below, so the search
  // query is untouched and focus stays on the control that changed.
  const preferences = readLibraryPreferences();
  let groupMode = preferences.groupMode;
  let sortMode = preferences.sortMode;
  function makeControl(captionText, options, initial, onChange) {
    const wrap = doc.createElement('label');
    wrap.className = 'fx-library-control';
    const caption = doc.createElement('span');
    caption.className = 'fx-library-control-label';
    caption.textContent = captionText;
    const select = doc.createElement('select');
    select.className = 'fx-library-select';
    select.setAttribute('aria-label', captionText);
    for (const [value, text] of options) {
      const option = doc.createElement('option');
      option.value = value;
      option.textContent = text;
      select.append(option);
    }
    select.value = initial;
    on(select, 'change', () => onChange(select.value));
    wrap.append(caption, select);
    return { wrap, select };
  }
  const controls = doc.createElement('div');
  controls.className = 'fx-library-controls';
  const groupControl = makeControl(tr('分组', 'Group by'),
    [['category', tr('分类', 'Category')], ['flat', tr('不分组', 'Flat')]],
    groupMode, value => {
      if (!isGroupMode(value) || value === groupMode) return;
      groupMode = value;
      writeLibraryPreferences(undefined, { groupMode, sortMode });
      render();
    });
  const sortControl = makeControl(tr('排序', 'Sort by'),
    [['catalog', tr('目录顺序', 'Catalog order')], ['name', tr('名称', 'Name')]],
    sortMode, value => {
      if (!isSortMode(value) || value === sortMode) return;
      sortMode = value;
      writeLibraryPreferences(undefined, { groupMode, sortMode });
      render();
    });
  controls.append(groupControl.wrap, sortControl.wrap);
  body.append(search, controls, list, empty);
  root.append(toggle, body);
  // Place the dock in the host's slot first, then move the host into it:
  // insertBefore needs the host still parented as its reference node.
  // Panel first (left dock), then the host: both are flex children of the
  // dock, so the panel takes layout space instead of pointer space.
  if (parent) parent.insertBefore(dock, host);
  dock.append(root, host);

  // Entry buttons are built once and pooled by kind, so re-rendering for
  // a query, group or sort change only moves existing nodes into the
  // organized order: click/drag listeners, ids and find text survive, and
  // the search and control elements themselves are never replaced.
  const byKind = new Map();
  for (const { entries } of libraryGroups()) {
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
      byKind.set(kind, el);
    }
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
  // Rebuild the list from the current query and preferences. Only list
  // children move, so keyboard focus on the search input or on the
  // control that changed is never stolen, and the query itself is read
  // from the untouched search input.
  function render() {
    select(-1);
    visible.length = 0;
    for (const child of [...list.children]) child.remove();
    for (const { group, entries } of organizeLibrary(search.value, groupMode, sortMode, zh)) {
      if (group !== null) {
        const header = doc.createElement('div');
        header.className = 'fx-library-group';
        header.textContent = libraryGroupLabel(group, zh);
        list.append(header);
      }
      for (const { kind } of entries) {
        const el = byKind.get(kind);
        if (el) { list.append(el); visible.push(el); }
      }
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

  on(search, 'input', render);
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
      if (search.value) { search.value = ''; render(); return; }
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
  render();
  let disposed = false;
  return {
    el: root,
    dock,
    search,
    groupBy: groupControl.select,
    sortBy: sortControl.select,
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
