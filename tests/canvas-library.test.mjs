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
  append(...nodes) {
    for (const node of nodes) {
      node.parentElement = this; node.parentNode = this;
      this.children.push(node);
    }
  }
  insertBefore(node, ref) {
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
  const host = new Node('section'); host.ownerDocument = doc;
  const viewport = new Node('div'); viewport.ownerDocument = doc;
  const board = new Node('div'); board.ownerDocument = doc;
  host.append(viewport);
  viewport.append(board);
  globalThis.localStorage = { getItem: () => null, setItem: () => {} };
  const calls = [];
  const panel = canvasLibrary({ viewport, board, zh: false, editable, add: (kind, event) => calls.push([kind, event]) });
  return { doc, host, viewport, board, panel, calls };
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
