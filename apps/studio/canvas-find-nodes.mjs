// SPDX-License-Identifier: AGPL-3.0-only
// Find / locate existing canvas nodes. Pure, DOM-free and audio-free.
//
// This module is the reusable core only: it indexes a caller-supplied
// snapshot of plain node descriptors and answers "which existing nodes
// match this query, in what order?". It never creates nodes, never writes
// audio configuration or undo history, and never performs navigation
// itself. A UI layer (not included here) turns a `locate` action into a
// scroll / reveal of the node and a `stale` / `cancel` action into no
// navigation. No user-facing strings or i18n live in this core.
//
// Input descriptors are plain data only:
//
//   { id, kind, title?, label?, aliases?: string[], visible?, locked? }
//
//   - `visible === false` excludes a node from results entirely; a missing
//     `visible` means visible.
//   - `locked === true` keeps a node findable and flags the result
//     `locked: true`; locating it never activates or edits it.
//
// The snapshot is never mutated, and neither are its descriptors.

export const MAX_FIND_NODES = 1024;

// Normalize one searchable value: NFKC, lowercase, trim, and collapse
// internal whitespace so exact / prefix comparisons ignore spacing.
function normalizeText(value) {
  if (typeof value !== 'string') return '';
  return value.normalize('NFKC').toLowerCase().trim().replace(/\s+/gu, ' ');
}

function normalizeList(value) {
  if (!Array.isArray(value)) return [];
  const out = [];
  for (const item of value) {
    const text = normalizeText(item);
    if (text) out.push(text);
  }
  return out;
}

// Build a search index over a snapshot. Returns one of:
//
//   { status: 'ok',       size, entries }  — at most MAX_FIND_NODES entries
//   { status: 'overflow', size, entries: [] } — fail closed above the bound
//   { status: 'invalid',  size: 0, entries: [] } — snapshot is not an array
//
// Entries keep snapshot order and carry pre-normalized searchable fields.
// Descriptors without a string `id` or `kind` cannot be located, so they
// are skipped (they still count toward the size / overflow bound).
export function createFindIndex(snapshot) {
  if (!Array.isArray(snapshot)) {
    return { status: 'invalid', size: 0, entries: [] };
  }
  if (snapshot.length > MAX_FIND_NODES) {
    return { status: 'overflow', size: snapshot.length, entries: [] };
  }
  const entries = [];
  for (let index = 0; index < snapshot.length; index += 1) {
    const node = snapshot[index];
    if (!node || typeof node !== 'object') continue;
    if (typeof node.id !== 'string' || !node.id) continue;
    if (typeof node.kind !== 'string' || !node.kind) continue;
    entries.push({
      id: node.id,
      kind: node.kind,
      locked: node.locked === true,
      hidden: node.visible === false,
      index,
      title: normalizeText(node.title),
      label: normalizeText(node.label),
      kindText: normalizeText(node.kind),
      aliases: normalizeList(node.aliases),
    });
  }
  return { status: 'ok', size: snapshot.length, entries };
}

function tokenMatches(entry, token) {
  return entry.title.includes(token)
    || entry.label.includes(token)
    || entry.kindText.includes(token)
    || entry.aliases.some(alias => alias.includes(token));
}

// Deterministic ranking tier for a node that already matched every token:
// 0 exact title, 1 title prefix, 2 title substring (or every token in the
// title), 3 anything else (kind / label / alias only). Ties keep snapshot
// order via the explicit `index` tie-breaker in searchFindIndex.
function rankFor(entry, phrase, tokens) {
  if (!entry.title) return 3;
  if (entry.title === phrase) return 0;
  if (entry.title.startsWith(phrase)) return 1;
  if (entry.title.includes(phrase) || tokens.every(token => entry.title.includes(token))) return 2;
  return 3;
}

// Search a previously built index. Returns `{ status, results }` where
// results are `{ id, kind, locked, rank }` in deterministic rank order
// (stable by snapshot order). An empty / whitespace query yields no
// results. An overflow or invalid index yields no results.
export function searchFindIndex(index, query) {
  if (!index || typeof index !== 'object' || !Array.isArray(index.entries)) {
    return { status: 'invalid', results: [] };
  }
  if (index.status === 'overflow') return { status: 'overflow', results: [] };
  if (index.status !== 'ok') return { status: index.status, results: [] };
  const tokens = normalizeText(query).split(' ').filter(Boolean);
  if (tokens.length === 0) return { status: 'ok', results: [] };
  const phrase = tokens.join(' ');
  const matched = [];
  for (const entry of index.entries) {
    if (entry.hidden) continue;
    if (!tokens.every(token => tokenMatches(entry, token))) continue;
    matched.push({ result: { id: entry.id, kind: entry.kind, locked: entry.locked, rank: rankFor(entry, phrase, tokens) }, index: entry.index });
  }
  matched.sort((a, b) => (a.result.rank - b.result.rank) || (a.index - b.index));
  return { status: 'ok', results: matched.map(item => item.result) };
}

// Convenience: index a snapshot and search it in one call. Equivalent to
// `searchFindIndex(createFindIndex(snapshot), query)`.
export function searchCanvasNodes(snapshot, query) {
  return searchFindIndex(createFindIndex(snapshot), query);
}

// Re-resolve one search result against the *current* snapshot. Returns a
// navigation-only action:
//
//   { type: 'locate', id, kind } — the id is still present, its kind is
//     unchanged, and it is not hidden. This applies equally to locked
//     results: locating never activates or edits a node.
//   { type: 'stale' } — the id is absent, its kind changed, it is now
//     hidden, the result is malformed, or the snapshot is not a usable
//     array (including above MAX_FIND_NODES). Navigates nowhere.
//
// With no snapshot supplied, the result itself is taken as authoritative
// (the caller has nothing newer to re-resolve against). This function
// never emits an `add` / insert action.
export function commitFindResult(result, snapshot) {
  if (!result || typeof result !== 'object'
    || typeof result.id !== 'string' || !result.id
    || typeof result.kind !== 'string' || !result.kind) {
    return { type: 'stale' };
  }
  if (snapshot === undefined) return { type: 'locate', id: result.id, kind: result.kind };
  if (!Array.isArray(snapshot) || snapshot.length > MAX_FIND_NODES) return { type: 'stale' };
  const current = snapshot.find(node => node && typeof node === 'object' && node.id === result.id);
  if (!current || current.kind !== result.kind || current.visible === false) return { type: 'stale' };
  return { type: 'locate', id: result.id, kind: result.kind };
}

// Initial keyboard state for one find session. `activeIndex` is -1 until
// an arrow key selects a result; `action` stays null until Enter or
// Escape finishes the session; `done` marks a finished session, after
// which keys are no-ops. Callers reset with a fresh createFindState()
// for a new search.
export function createFindState() {
  return { activeIndex: -1, action: null, done: false };
}

// Advance the find state machine by one key. Pure: the input state is
// never mutated; no-ops return the input state unchanged and transitions
// return a new state object.
//
//   'ArrowDown' / 'ArrowUp' — cycle the active result with wrap-around;
//     a no-op when there are no results.
//   'Enter' — commit the active result via commitFindResult. A no-op
//     when there is no active result. Pass the current snapshot as the
//     fourth argument so a vanished / re-kinded / newly hidden target
//     commits as `{ type: 'stale' }` instead of navigating.
//   'Escape' — cancel the session with action `{ type: 'cancel' }`.
//
// Any other key, and any key after Enter / Escape, is a no-op.
export function handleKey(state, key, results, snapshot) {
  if (!state || typeof state !== 'object' || state.done) return state;
  const list = Array.isArray(results) ? results : [];
  if (key === 'ArrowDown' || key === 'ArrowUp') {
    if (list.length === 0) return state;
    const active = Number.isInteger(state.activeIndex) && state.activeIndex >= 0 && state.activeIndex < list.length
      ? state.activeIndex : -1;
    const next = key === 'ArrowDown'
      ? (active + 1) % list.length
      : (active <= 0 ? list.length - 1 : active - 1);
    return { ...state, activeIndex: next };
  }
  if (key === 'Enter') {
    if (!Number.isInteger(state.activeIndex) || state.activeIndex < 0 || state.activeIndex >= list.length) return state;
    return { ...state, action: commitFindResult(list[state.activeIndex], snapshot), done: true };
  }
  if (key === 'Escape') {
    return { ...state, action: { type: 'cancel' }, done: true };
  }
  return state;
}
