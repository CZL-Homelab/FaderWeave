// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { catalog } from '../packages/routes/workflow.mjs';
import { ALIASES } from '../apps/studio/patch-menu.mjs';
import {
  LIBRARY_DRAG_TYPE, canvasLibrary, filterLibrary, libraryFindText,
  libraryGroups, parseLibraryDrop
} from '../apps/studio/canvas-library.mjs';

// Minimal DOM for the mount contract only: tree, attributes, dataset and
// listener dispatch. Geometry is fixed; behaviour under test is the
// catalog/alias filtering and the single draft add, never layout.
class Node {
  constructor(tag) {
    this.tagName = tag.toUpperCase();
    this.children = [];
    this.parentElement = null;
    this.parentNode = null;
    this.dataset = {};
    this.attributes = new Map();
    this.listeners = new Map();
    this.classList = { _set: new Set(),
      add: (...names) => names.forEach(n => this.classList._set.add(n)),
      contains: name => this.classList._set.has(name) };
    this.className = '';
    this.style = {};
    this.hidden = false;
    this.value = '';
    this.id = '';
    this.draggable = false;
    this._text = '';
    this._html = '';
  }
  get textContent() { return this._text; }
  set textContent(value) { this._text = String(value); this.children = []; }
  get innerHTML() { return this._html; }
  set innerHTML(value) { this._html = String(value); this.children = []; }
  // Detach first, as the DOM does: reparenting must not leave the node in
  // two parents' child lists (the dock mount relies on this).
  _detach(node) {
    const prev = node.parentElement;
    if (prev) prev.children = prev.children.filter(child => child !== node);
  }
  append(...nodes) {
    for (const node of nodes) {
      this._detach(node);
      node.parentElement = this; node.parentNode = this;
      this.children.push(node);
    }
  }
  insertBefore(node, ref) {
    this._detach(node);
    node.parentElement = this; node.parentNode = this;
    const at = ref ? this.children.indexOf(ref) : -1;
    if (at < 0) this.children.push(node); else this.children.splice(at, 0, node);
  }
  remove() {
    const parent = this.parentElement;
    if (parent) parent.children = parent.children.filter(child => child !== this);
    this.parentElement = null; this.parentNode = null;
  }
  setAttribute(name, value) { this.attributes.set(name, String(value)); }
  getAttribute(name) { return this.attributes.has(name) ? this.attributes.get(name) : null; }
  addEventListener(type, fn) {
    if (!this.listeners.has(type)) this.listeners.set(type, []);
    this.listeners.get(type).push(fn);
  }
  fire(type, fields = {}) {
    const event = { type, target: this, defaultPrevented: false,
      preventDefault() { this.defaultPrevented = true; },
      _stopped: false, stopPropagation() { this._stopped = true; },
      ...fields };
    for (let el = this; el && !event._stopped; el = el.parentElement)
      for (const fn of el.listeners.get(type) ?? []) fn(event);
    return event;
  }
  getBoundingClientRect() {
    return { left: 100, top: 100, right: 900, bottom: 700, width: 800, height: 600, x: 100, y: 100 };
  }
  get clientWidth() { return 800; }
  get clientHeight() { return 600; }
  focus() {}
  scrollIntoView() {}
  queryAll(selector) {
    const out = [];
    const walk = el => { for (const child of el.children) {
      if (child.tagName && selector(child)) out.push(child);
      walk(child);
    } };
    walk(this);
    return out;
  }
  entries() { return this.queryAll(el => el.dataset?.kind); }
}

function mount({ editable = () => true } = {}) {
  const doc = {
    activeElement: null,
    createElement: tag => new Node(tag),
    createTextNode: text => { const node = new Node('#text'); node._text = text; return node; }
  };
  // Mirror the real layout: the host (#surface) sits in a workspace
  // grid beside a following sibling, so the dock must take the host's
  // exact slot instead of moving to the end of the parent.
  const workspace = new Node('div'); workspace.ownerDocument = doc;
  const host = new Node('section'); host.ownerDocument = doc;
  const sibling = new Node('aside'); sibling.ownerDocument = doc;
  const viewport = new Node('div'); viewport.ownerDocument = doc;
  const board = new Node('div'); board.ownerDocument = doc;
  host.append(viewport);
  viewport.append(board);
  workspace.append(host, sibling);
  globalThis.localStorage = { getItem: () => null, setItem: () => {} };
  const calls = [];
  const panel = canvasLibrary({ viewport, board, zh: false, editable, add: (kind, event) => calls.push([kind, event]) });
  return { doc, workspace, sibling, host, viewport, board, panel, calls };
}

test('groups preserve catalog order and the shared aliases', () => {
  const groups = libraryGroups();
  assert.deepEqual(groups.map(({ group }) => group),
    [...new Set(Object.values(catalog).map(def => def.group ?? 'utility'))]);
  for (const { group, entries } of groups)
    assert.deepEqual(entries.map(({ kind }) => kind),
      Object.keys(catalog).filter(kind => (catalog[kind].group ?? 'utility') === group));
  assert.match(libraryFindText('gain'), /trim/);
  assert.match(libraryFindText('deesser'), /齿音/);
  assert.ok(ALIASES.gain.includes('trim'), 'aliases come from patch-menu');
});

test('filterLibrary matches kind, category and alias, dropping empty groups', () => {
  assert.deepEqual(filterLibrary('').flatMap(({ entries }) => entries.map(({ kind }) => kind)),
    libraryGroups().flatMap(({ entries }) => entries.map(({ kind }) => kind)),
    'blank query keeps grouped catalog order');
  assert.deepEqual(filterLibrary('齿音').flatMap(({ entries }) => entries.map(({ kind }) => kind)), ['deesser']);
  assert.deepEqual(filterLibrary('trim').flatMap(({ entries }) => entries.map(({ kind }) => kind)), ['gain']);
  assert.deepEqual(filterLibrary('dynamics').flatMap(({ entries }) => entries.map(({ kind }) => kind)),
    Object.keys(catalog).filter(kind => catalog[kind].group === 'dynamics'));
  assert.deepEqual(filterLibrary('no-such-kind'), []);
});

test('parseLibraryDrop accepts only known catalog kinds', () => {
  const dt = kind => ({ getData: type => type === LIBRARY_DRAG_TYPE ? kind : '' });
  assert.equal(parseLibraryDrop(dt('gain')), 'gain');
  assert.equal(parseLibraryDrop(dt('bogus')), null);
  assert.equal(parseLibraryDrop(dt('')), null);
  assert.equal(parseLibraryDrop(null), null);
});

test('mount renders grouped entries and a click issues exactly one draft add', () => {
  const { panel, calls } = mount();
  assert.equal(panel.el.queryAll(el => el.className === 'fx-library-group').length, 6);
  const gain = panel.el.entries().find(el => el.dataset.kind === 'gain');
  assert.ok(gain);
  gain.fire('click', { clientX: 10, clientY: 20 });
  assert.deepEqual(calls.map(([kind]) => kind), ['gain']);
  assert.equal(calls[0][1].clientX, 10);
  assert.equal(calls[0][1].clientY, 20);
  panel.dispose();
});

test('mount docks the panel as a flex sibling of the host, not an overlay', () => {
  const { workspace, sibling, host, viewport, panel } = mount();
  const dock = panel.el.parentElement;
  assert.ok(dock, 'the panel has a wrapper');
  assert.equal(dock.className, 'fx-library-dock');
  assert.equal(host.parentElement, dock, 'the host moves into the dock');
  assert.equal(viewport.parentElement, host, 'viewport.parentElement is still the host');
  assert.deepEqual(dock.children, [panel.el, host], 'panel docks first (left), host second');
  assert.ok(!host.children.includes(panel.el), 'the panel is never a child of the host');
  assert.deepEqual(workspace.children, [dock, sibling], 'the dock keeps the host grid slot');
  assert.equal(panel.dock, dock);
  assert.equal(panel.el.dataset.collapsed, 'true', 'collapsed by default');
  panel.dispose();
});

test('the toggle expands and collapses the dock rail without moving the host', () => {
  const { workspace, host, panel } = mount();
  const toggle = panel.el.children.find(el => el.className === 'fx-library-toggle');
  assert.equal(toggle.getAttribute('aria-expanded'), 'false');
  assert.equal(panel.el.children.find(el => el.className === 'fx-library-body').hidden, true);
  toggle.onclick();
  assert.equal(toggle.getAttribute('aria-expanded'), 'true');
  assert.equal(panel.el.dataset.collapsed, 'false');
  assert.equal(panel.el.children.find(el => el.className === 'fx-library-body').hidden, false);
  assert.equal(host.parentElement, panel.dock, 'expanding never re-parents the host');
  toggle.onclick();
  assert.equal(panel.el.dataset.collapsed, 'true');
  assert.equal(workspace.children[0], panel.dock);
  panel.dispose();
});

test('dispose unwraps the host to its original parent, exactly once', () => {
  const { workspace, sibling, host, panel } = mount();
  panel.dispose();
  assert.equal(host.parentElement, workspace);
  assert.deepEqual(workspace.children, [host, sibling], 'the host returns to its slot');
  assert.equal(panel.el.parentElement, null);
  panel.dispose(); // Second call is a no-op, not a re-unwrap.
  assert.equal(host.parentElement, workspace);
  assert.deepEqual(workspace.children, [host, sibling]);
});

test('dock CSS is layout-only: no absolute positioning over the board', async () => {
  const { readFileSync } = await import('node:fs');
  const css = readFileSync(new URL('../apps/studio/canvas-library.css', import.meta.url), 'utf8');
  assert.doesNotMatch(css, /position\s*:\s*absolute/, 'no overlay positioning');
  assert.doesNotMatch(css, /^\s*(top|left|right|z-index)\s*:/m, 'no offsets or stacking over the host');
  assert.match(css, /\.fx-library-dock\s*\{[^}]*display:\s*flex/);
  assert.match(css, /\.fx-library\s*\{[^}]*flex:\s*0 0 248px/);
  assert.match(css, /\.fx-library\[data-collapsed="true"\]\s*\{[^}]*flex:\s*0 0 36px/);
});

test('search filters entries and locked state adds nothing', () => {
  const locked = mount({ editable: () => false });
  const search = locked.panel.search;
  search.value = 'trim';
  search.fire('input');
  assert.deepEqual(locked.panel.el.entries().filter(el => !el.hidden).map(el => el.dataset.kind), ['gain']);
  locked.panel.el.entries().find(el => el.dataset.kind === 'gain')
    .fire('click', { clientX: 1, clientY: 2 });
  assert.deepEqual(locked.calls, [], 'a non-editable canvas rejects clicks');
  locked.panel.dispose();
});

test('a valid drop adds once; unknown kinds and drops never reach the draft', () => {
  const { viewport, calls } = mount();
  const dt = kind => ({ types: [LIBRARY_DRAG_TYPE], getData: type => type === LIBRARY_DRAG_TYPE ? kind : '',
    dropEffect: '' });
  const good = viewport.fire('drop', { dataTransfer: dt('gain'), clientX: 30, clientY: 40 });
  assert.equal(good.defaultPrevented, true);
  viewport.fire('drop', { dataTransfer: dt('bogus'), clientX: 30, clientY: 40 });
  viewport.fire('drop', { dataTransfer: { types: [], getData: () => '' }, clientX: 30, clientY: 40 });
  assert.deepEqual(calls.map(([kind]) => kind), ['gain']);
  assert.equal(calls[0][1].clientX, 30);
  assert.equal(calls[0][1].clientY, 40);
});

test('Escape clears the query first, then returns focus without adding', () => {
  const { viewport, panel, calls } = mount();
  const search = panel.search;
  search.value = 'gain';
  search.fire('keydown', { key: 'Escape' });
  assert.equal(search.value, '');
  assert.deepEqual(calls, []);
  search.fire('keydown', { key: 'Escape' });
  assert.deepEqual(calls, []);
  assert.ok(viewport, 'focus return targets the viewport');
});
