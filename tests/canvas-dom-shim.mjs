// SPDX-License-Identifier: AGPL-3.0-only
// Test-only DOM shim for measuring the Studio canvas render path in Node.
// 仅测试用 DOM 替身：在 Node 中运行真实画布模块并统计操作。
// This is not a browser. It models only what apps/studio/canvas-*.mjs and
// apps/console/graph.mjs touch: absolute positioning by style.left/top/width/
// height, class/dataset/attribute state, a small selector engine, event
// capture/bubble, a synchronous MutationObserver queue and operation counters.
// Layout is the border-box integer-pixel model the canvas itself writes; it is
// never used to claim real browser timings.

const VOID = new Set(['input', 'br', 'img', 'hr', 'meta', 'link']);
const ENTITIES = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: '\u00a0' };
const decode = text => String(text).replace(/&(#x?[0-9a-fA-F]+|[a-zA-Z]+);/g, (all, body) => {
  if (body[0] === '#') {
    const code = body[1] === 'x' || body[1] === 'X' ? parseInt(body.slice(2), 16) : parseInt(body.slice(1), 10);
    return Number.isFinite(code) ? String.fromCodePoint(code) : all;
  }
  return ENTITIES[body.toLowerCase()] ?? all;
});
const dash = name => name.replace(/[A-Z]/g, c => '-' + c.toLowerCase());
const px = value => {
  const n = parseFloat(value);
  return Number.isFinite(n) ? n : 0;
};

// --- selectors ------------------------------------------------------------
// Supports: tag, .class, #id, [attr], [attr="v"], [attr=v], :not(.class),
// :not([attr]), comma lists and descendant combinators - the forms the canvas
// modules actually query. No pseudo-classes beyond :not, no > or ~.
function parseCompound(text) {
  const out = { tag: null, classes: [], id: null, attrs: [], nots: [] };
  const re = /(^[a-zA-Z][\w-]*)|\.([\w-]+)|#([\w-]+)|\[([\w-]+)(?:=[^\]"]*"([^"]*)"|[=]?'([^']*)'|=([^\]"\s]+))?\]|:not\(\.([\w-]+)\)|:not\(\[([\w-]+)\]\)/g;
  let index = 0, match;
  while ((match = re.exec(text))) {
    if (match.index !== index) throw new Error('Unsupported selector: ' + text);
    index = re.lastIndex;
    if (match[1]) out.tag = match[1].toLowerCase();
    else if (match[2]) out.classes.push(match[2]);
    else if (match[3]) out.id = match[3];
    else if (match[4]) {
      const value = match[5] ?? match[6] ?? match[7];
      out.attrs.push([match[4], value !== undefined, value ?? '']);
    } else if (match[8]) out.nots.push({ class: match[8] });
    else if (match[9]) out.nots.push({ attr: match[9] });
  }
  if (index !== text.length) throw new Error('Unsupported selector: ' + text);
  return out;
}
function parseSelector(selector) {
  return selector.split(',').map(part => part.trim().split(/\s+/).filter(Boolean).map(parseCompound));
}
function matchCompound(el, part) {
  if (part.tag && el.tagName.toLowerCase() !== part.tag) return false;
  for (const name of part.classes) if (!el.classList.contains(name)) return false;
  if (part.id && el.id !== part.id) return false;
  for (const [name, hasValue, value] of part.attrs) {
    const actual = el.getAttribute(name);
    if (!hasValue) { if (actual === null) return false; continue; }
    if (actual !== value) return false;
  }
  for (const not of part.nots) {
    if (not.class && el.classList.contains(not.class)) return false;
    if (not.attr && el.getAttribute(not.attr) !== null) return false;
  }
  return true;
}
function matchSelector(el, entry) {
  return entry.groups.some(chain => {
    if (!matchCompound(el, chain[chain.length - 1])) return false;
    let node = el.parentNode;
    while (node && node.nodeType !== 1) node = node.parentNode;
    for (let i = chain.length - 2; i >= 0; i--) {
      while (node && !matchCompound(node, chain[i])) node = node.parentNode;
      if (!node) return false;
      node = node.parentNode;
      while (node && node.nodeType !== 1) node = node.parentNode;
    }
    return true;
  });
}
const compiled = new Map();
const use = selector => {
  let entry = compiled.get(selector);
  if (!entry) compiled.set(selector, entry = { groups: parseSelector(selector) });
  return entry;
};

// --- mini HTML parser for innerHTML ---------------------------------------
// Handles the well-formed markup the canvas modules generate (sections, divs,
// spans, buttons, inputs, textareas, svg). Not a general parser.
function parseInto(root, html) {
  const doc = root.ownerDocument;
  const stack = [root];
  const pushText = value => {
    const text = doc.createTextNode(decode(value));
    text.parentNode = stack.at(-1);
    stack.at(-1).childNodes.push(text);
  };
  let cursor = 0;
  while (cursor < html.length) {
    const open = html.indexOf('<', cursor);
    if (open < 0) { pushText(html.slice(cursor)); break; }
    if (open > cursor) pushText(html.slice(cursor, open));
    const close = html.indexOf('>', open);
    if (close < 0) { pushText(html.slice(open)); break; }
    const tag = html.slice(open + 1, close);
    cursor = close + 1;
    if (tag[0] === '/') {
      if (stack.length > 1) stack.pop();
      continue;
    }
    const selfClose = tag.endsWith('/');
    const body = selfClose ? tag.slice(0, -1) : tag;
    const nameMatch = /^([a-zA-Z][\w:-]*)/.exec(body);
    if (!nameMatch) continue;
    const name = nameMatch[1];
    const el = doc.createElement(name);
    const attrRe = /([\w:-]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))?/g;
    attrRe.lastIndex = nameMatch[0].length;
    let attr;
    while ((attr = attrRe.exec(body))) {
      if (!attr[1]) continue;
      el.setAttribute(attr[1], decode(attr[2] ?? attr[3] ?? attr[4] ?? ''));
    }
    stack.at(-1).appendChild(el);
    if (!selfClose && !VOID.has(name.toLowerCase())) stack.push(el);
  }
}

// --- elements ---------------------------------------------------------------
class Style {
  constructor(el) {
    this._el = el;
    this._store = Object.create(null);
    return new Proxy(this, {
      set(target, prop, value) {
        if (typeof prop !== 'string') return false;
        const next = String(value);
        if (target._store[prop] === next) return true;
        target._store[prop] = next;
        target._el._count.styleWrites++;
        target._el._mutate('style');
        return true;
      },
      get(target, prop) {
        if (prop === '_store' || prop === '_el') return target[prop];
        if (prop === 'setProperty') return (name, value) => {
          const next = String(value);
          if (target._store[name] === next) return;
          target._store[name] = next;
          target._el._count.styleWrites++;
          target._el._mutate('style');
        };
        if (prop === 'getPropertyValue') return name => target._store[name] ?? '';
        if (prop === 'removeProperty') return name => {
          delete target._store[name];
          target._el._mutate('style');
        };
        return target._store[prop];
      }
    });
  }
}

class El {
  constructor(doc, nodeType = 1, tagName = 'div') {
    this.nodeType = nodeType;
    this.tagName = nodeType === 11 ? '' : tagName;
    this.localName = tagName;
    this.namespaceURI = null;
    this.ownerDocument = doc;
    this.childNodes = [];
    this.parentNode = null;
    this._attrs = new Map();
    this._classes = new Set();
    this._dataset = Object.create(null);
    this._style = new Style(this);
    this._listeners = [];
    this._count = doc?._count ?? { styleWrites: 0, classWrites: 0, attrWrites: 0, dWrites: 0,
      styleWritesIgnore: 0, rectReads: 0, offsetReads: 0, childListOps: 0, created: 0 };
    this.min = ''; this.max = ''; this.step = ''; this.disabled = false;
    this._doc = doc;
    this._pointerCaptures = new Set();
    this._rect = null;
    this.value = '';
    this.title = '';
    this.id = '';
    this.tabIndex = -1;
    this.scrollLeft = 0;
    this.scrollTop = 0;
    this._connected = false;
    this.onclick = null;
    this._datasetProxy = new Proxy(this._dataset, {
      set: (target, key, value) => {
        if (typeof key !== 'string') return false;
        target[key] = String(value);
        this.setAttribute('data-' + dash(key), String(value));
        return true;
      },
      deleteProperty: (target, key) => {
        delete target[key];
        this.removeAttribute('data-' + dash(key));
        return true;
      },
      get: (target, key) => (typeof key === 'string' ? target[key] : undefined),
      has: (target, key) => typeof key === 'string' && key in target,
      ownKeys: target => Reflect.ownKeys(target),
      getOwnPropertyDescriptor: (target, key) => Reflect.getOwnPropertyDescriptor(target, key)
    });
  }
  get dataset() { return this._datasetProxy; }
  get style() { return this._style; }
  get hidden() { return this._attrs.has('hidden'); }
  set hidden(value) {
    if (value) this.setAttribute('hidden', '');
    else this.removeAttribute('hidden');
  }
  get isConnected() { return this._connected; }
  get classList() {
    const self = this;
    const commit = () => {
      const value = [...self._classes].join(' ');
      const prior = self._attrs.get('class') ?? null;
      if (prior === value) return;
      if (value) self._attrs.set('class', value);
      else self._attrs.delete('class');
      self._count.classWrites++;
      self._mutate('class');
    };
    return {
      add: (...names) => { let changed = false; for (const n of names) if (!self._classes.has(n)) { self._classes.add(n); changed = true; } if (changed) commit(); },
      remove: (...names) => { let changed = false; for (const n of names) if (self._classes.delete(n)) changed = true; if (changed) commit(); },
      contains: name => self._classes.has(name),
      toggle: (name, force) => {
        const on = force === undefined ? !self._classes.has(name) : !!force;
        if (on) self._classes.add(name);
        else self._classes.delete(name);
        commit();
        return on;
      }
    };
  }
  get className() { return this._attrs.get('class') ?? ''; }
  set className(value) {
    this._classes = new Set(String(value).split(/\s+/).filter(Boolean));
    if (value) this._attrs.set('class', String(value));
    else this._attrs.delete('class');
    this._count.classWrites++;
    this._mutate('class');
  }
  get children() { return this.childNodes.filter(n => n.nodeType === 1); }
  get firstChild() { return this.childNodes[0] ?? null; }
  get lastChild() { return this.childNodes.at(-1) ?? null; }
  get firstElementChild() { return this.children[0] ?? null; }
  get lastElementChild() { return this.children.at(-1) ?? null; }
  get parentElement() {
    let node = this.parentNode;
    while (node && node.nodeType !== 1) node = node.parentNode;
    return node;
  }
  get valueAsNumber() { const n = Number(this.value); return this.value === '' ? NaN : n; }
  setAttribute(name, value) {
    const next = String(value);
    const prior = this._attrs.get(name) ?? null;
    if (prior === next) return;
    this._attrs.set(name, next);
    if (name === 'min' || name === 'max' || name === 'step') this[name] = next;
    if (name.startsWith('data-')) this._dataset[name.slice(5).replace(/-([a-zA-Z])/g, (_, c) => c.toUpperCase())] = next;
    if (name === 'disabled') this.disabled = true;
    if (name === 'class') this._classes = new Set(next.split(/\s+/).filter(Boolean));
    this._count.attrWrites++;
    // Only cable path data counts as a wire-path write; static icon markup
    // parsed into buttons is not wire churn.
    if (name === 'd' && this.parentNode?.classList?.contains('wire')) this._count.dWrites++;
    this._mutate(name);
  }
  getAttribute(name) { return this._attrs.get(name) ?? null; }
  removeAttribute(name) {
    if (!this._attrs.has(name)) return;
    this._attrs.delete(name);
    if (name === 'min' || name === 'max' || name === 'step') this[name] = '';
    if (name.startsWith('data-')) delete this._dataset[name.slice(5).replace(/-([a-zA-Z])/g, (_, c) => c.toUpperCase())];
    if (name === 'disabled') this.disabled = false;
    if (name === 'class') this._classes.clear();
    this._mutate(name);
  }
  hasAttribute(name) { return this._attrs.has(name); }
  _mutate(attributeName) {
    this._doc?._mutations.push({ target: this, type: 'attributes', attributeName });
  }
  _mutateChildren() {
    this._doc?._mutations.push({ target: this, type: 'childList' });
    this._count.childListOps++;
  }
  _attach(node) {
    node.parentNode?.childNodes.splice(node.parentNode.childNodes.indexOf(node), 1);
    node.parentNode = this;
    this.childNodes.push(node);
    if (this._connected) this._mark(node, true);
  }
  _mark(node, value) {
    if (node.nodeType !== 1) return;
    node._connected = value;
    for (const child of node.childNodes) this._mark(child, value);
  }
  appendChild(node) {
    if (node.nodeType === 11) {
      for (const child of [...node.childNodes]) this.appendChild(child);
      node.childNodes.length = 0;
      return node;
    }
    this._attach(node);
    this._mutateChildren();
    return node;
  }
  append(...nodes) {
    for (const node of nodes) this.appendChild(node);
  }
  prepend(...nodes) {
    for (const node of nodes) {
      node.parentNode?.childNodes.splice(node.parentNode.childNodes.indexOf(node), 1);
      node.parentNode = this;
      this.childNodes.unshift(node);
      if (this._connected) this._mark(node, true);
    }
    if (nodes.length) this._mutateChildren();
  }
  after(node) {
    const parent = this.parentNode;
    if (!parent) return;
    const index = parent.childNodes.indexOf(this);
    node.parentNode?.childNodes.splice(node.parentNode.childNodes.indexOf(node), 1);
    node.parentNode = parent;
    parent.childNodes.splice(index + 1, 0, node);
    if (parent._connected) this._mark(node, true);
    parent._mutateChildren();
  }
  before(node) {
    const parent = this.parentNode;
    if (!parent) return;
    const index = parent.childNodes.indexOf(this);
    node.parentNode?.childNodes.splice(node.parentNode.childNodes.indexOf(node), 1);
    node.parentNode = parent;
    parent.childNodes.splice(index, 0, node);
    if (parent._connected) this._mark(node, true);
    parent._mutateChildren();
  }
  remove() {
    const parent = this.parentNode;
    if (!parent) return;
    parent.childNodes.splice(parent.childNodes.indexOf(this), 1);
    this.parentNode = null;
    this._mark(this, false);
    parent._mutateChildren();
  }
  replaceChildren(...nodes) {
    const had = this.childNodes.length > 0;
    for (const node of this.childNodes) {
      node.parentNode = null;
      this._mark(node, false);
    }
    this.childNodes.length = 0;
    this.append(...nodes);
    if (had) this._mutateChildren();
  }
  contains(other) {
    for (let node = other; node; node = node.parentNode) if (node === this) return true;
    return false;
  }
  // --- geometry model: only what the canvas writes (border-box, integer px)
  get offsetLeft() { this._count.offsetReads++; return px(this._style._store.left); }
  get offsetTop() { this._count.offsetReads++; return px(this._style._store.top); }
  get offsetWidth() { this._count.offsetReads++; return px(this._style._store.width); }
  get offsetHeight() { this._count.offsetReads++; return px(this._style._store.height); }
  get clientWidth() { return px(this._style._store.width); }
  get clientHeight() { return px(this._style._store.height); }
  getBoundingClientRect() {
    this._count.rectReads++;
    const width = px(this._style._store.width), height = px(this._style._store.height);
    if (this._rect) {
      const { left, top } = this._rect;
      return { left, top, right: left + (this._rect.width ?? width), bottom: top + (this._rect.height ?? height),
        width: this._rect.width ?? width, height: this._rect.height ?? height, x: left, y: top };
    }
    let x = px(this._style._store.left), y = px(this._style._store.top);
    for (let node = this.parentNode; node && node.nodeType === 1; node = node.parentElement) {
      x += px(node._style?._store?.left);
      y += px(node._style?._store?.top);
      if (node._rect) {
        x += node._rect.left;
        y += node._rect.top;
        break;
      }
    }
    return { left: x, top: y, right: x + width, bottom: y + height, width, height, x, y };
  }
  scrollTo(x, y) { this.scrollLeft = x; this.scrollTop = y; }
  scrollBy(x, y) { this.scrollLeft += x; this.scrollTop += y; }
  focus() { if (this._doc) this._doc.activeElement = this; }
  select() {}
  blur() { if (this._doc && this._doc.activeElement === this) this._doc.activeElement = this._doc.body; }
  setPointerCapture(id) { this._pointerCaptures.add(id); }
  releasePointerCapture(id) { this._pointerCaptures.delete(id); }
  hasPointerCapture(id) { return this._pointerCaptures.has(id); }
  // --- queries
  matches(selector) { return matchSelector(this, use(selector)); }
  closest(selector) {
    const entry = use(selector);
    for (let node = this; node && node.nodeType === 1; node = node.parentElement) {
      if (matchSelector(node, entry)) return node;
    }
    return null;
  }
  querySelector(selector) {
    const entry = use(selector);
    const walk = node => {
      for (const child of node.childNodes) {
        if (child.nodeType !== 1) continue;
        if (matchSelector(child, entry)) return child;
        const found = walk(child);
        if (found) return found;
      }
      return null;
    };
    return walk(this);
  }
  querySelectorAll(selector) {
    const entry = use(selector);
    const found = [];
    const walk = node => {
      for (const child of node.childNodes) {
        if (child.nodeType !== 1) continue;
        if (matchSelector(child, entry)) found.push(child);
        walk(child);
      }
    };
    walk(this);
    return found;
  }
  // --- events
  addEventListener(type, fn, options = {}) {
    const entry = { type, fn, capture: !!options.capture };
    this._listeners.push(entry);
    if (options.signal?.aborted) this._listeners.pop();
    else options.signal?.addEventListener('abort', () => {
      const index = this._listeners.indexOf(entry);
      if (index >= 0) this._listeners.splice(index, 1);
    }, { once: true });
  }
  removeEventListener(type, fn, options = {}) {
    const index = this._listeners.findIndex(item => item.type === type && item.fn === fn &&
      item.capture === !!options.capture);
    if (index >= 0) this._listeners.splice(index, 1);
  }
  dispatchEvent(event) {
    if (!event.target) { try { Object.defineProperty(event, 'target', { value: this, configurable: true }); } catch {} }
    event.preventDefault ??= function () { this.defaultPrevented = true; };
    event.stopPropagation ??= function () { this._stopPropagation = true; };
    event.stopImmediatePropagation ??= function () { this._stopImmediate = true; };
    event.defaultPrevented ??= false;
    const path = [];
    for (let node = event.target; node; node = node.parentNode) path.push(node);
    for (let i = path.length - 1; i >= 0; i--) {
      const node = path[i];
      for (const entry of [...node._listeners]) {
        if (entry.type !== event.type || !entry.capture) continue;
        entry.fn.call(node, event);
        if (event._stopImmediate) break;
      }
      if (event._stopPropagation || event._stopImmediate) break;
    }
    if (!event._stopPropagation && !event._stopImmediate) {
      for (let i = 0; i < path.length; i++) {
        const node = path[i];
        for (const entry of [...node._listeners]) {
          if (entry.type !== event.type || entry.capture) continue;
          entry.fn.call(node, event);
          if (event._stopImmediate) break;
        }
        if (i === 0 && typeof node['on' + event.type] === 'function') node['on' + event.type].call(node, event);
        if (event._stopPropagation || event._stopImmediate) break;
      }
    }
    return !event.defaultPrevented;
  }
  get textContent() {
    return this.childNodes.map(node => node.textContent).join('');
  }
  set textContent(value) {
    for (const node of this.childNodes) node.parentNode = null;
    this.childNodes.length = 0;
    const text = String(value ?? '');
    if (text !== '') {
      const node = this._doc?.createTextNode(text) ?? { nodeType: 3, data: text };
      node.parentNode = this;
      this.childNodes.push(node);
    }
  }
  get innerHTML() { return this._html ?? ''; }
  set innerHTML(value) {
    this._html = String(value);
    for (const node of this.childNodes) node.parentNode = null;
    this.childNodes.length = 0;
    parseInto(this, this._html);
    this._mutateChildren();
  }
}

// --- document / window ------------------------------------------------------
export function createDom() {
  const count = {
    rectReads: 0, offsetReads: 0, styleWrites: 0, classWrites: 0,
    attrWrites: 0, dWrites: 0, childListOps: 0, created: 0
  };
  const mutations = [];
  const frames = [];
  let frameId = 0;
  const doc = {
    _count: count, _mutations: mutations,
    svgNamespace: 'http://www.w3.org/2000/svg',
    activeElement: null, hidden: false,
    createElement: tag => { count.created++; return new El(doc, 1, tag); },
    createElementNS: (ns, tag) => {
      count.created++;
      const el = new El(doc, 1, tag);
      el.namespaceURI = ns;
      return el;
    },
    createDocumentFragment: () => { count.created++; return new El(doc, 11, ''); },
    createTextNode: data => ({ nodeType: 3, data: String(data), parentNode: null,
      get textContent() { return this.data; } }),
    addEventListener: () => {}, removeEventListener: () => {},
    getElementById: () => null
  };
  const body = doc.createElement('div');
  body.className = 'doc-body';
  body._connected = true;
  doc.body = body;
  doc.documentElement = body;
  doc.querySelector = selector => body.querySelector(selector);
  doc.querySelectorAll = selector => body.querySelectorAll(selector);
  const win = {
    document: doc,
    addEventListener: () => {}, removeEventListener: () => {},
    getComputedStyle: () => ({}),
    requestAnimationFrame: fn => { frames.push({ id: ++frameId, fn }); return frameId; },
    cancelAnimationFrame: id => {
      const index = frames.findIndex(frame => frame.id === id);
      if (index >= 0) frames.splice(index, 1);
    },
    performance: { now: () => Number(process.hrtime.bigint() / 1000n) / 1000 },
    MutationObserver: class {
      constructor(callback) { this._callback = callback; this._roots = []; }
      observe(target, options = {}) { this._roots.push({ target, options }); }
      disconnect() { this._roots.length = 0; }
      takeRecords() {
        const roots = this._roots;
        const drained = mutations.splice(0, mutations.length);
        return drained.filter(record => {
          for (const { target, options } of roots) {
            if (target !== record.target && !target.contains(record.target)) continue;
            if (record.type === 'childList') return true;
            const filter = options.attributeFilter;
            if (!Array.isArray(filter) || filter.includes(record.attributeName)) return true;
          }
          return false;
        });
      }
    }
  };
  doc.defaultView = win;
  const storage = new Map();
  const localStorage = {
    getItem: key => storage.get(key) ?? null,
    setItem: (key, value) => storage.set(key, String(value)),
    removeItem: key => storage.delete(key),
    clear: () => storage.clear()
  };
  const install = () => {
    globalThis.document = doc;
    globalThis.window = win;
    globalThis.localStorage = localStorage;
    globalThis.CSS ??= { escape: value => String(value).replace(/["\\]/g, '\\$&') };
    globalThis.requestAnimationFrame ??= win.requestAnimationFrame;
    globalThis.cancelAnimationFrame ??= win.cancelAnimationFrame;
    globalThis.performance ??= win.performance;
    globalThis.MutationObserver ??= win.MutationObserver;
  };
  const uninstall = () => {
    for (const key of ['document', 'window', 'localStorage', 'CSS', 'requestAnimationFrame', 'cancelAnimationFrame', 'MutationObserver']) {
      delete globalThis[key];
    }
  };
  const pumpFrames = () => {
    let ran = 0;
    while (frames.length) {
      const frame = frames.shift();
      frame.fn(win.performance.now());
      if (++ran > 1000) throw new Error('frame pump loop');
    }
    return ran;
  };
  const resetCounts = () => {
    for (const key of Object.keys(count)) count[key] = 0;
    mutations.length = 0;
    frames.length = 0;
  };
  install();
  return { doc, win, body, count, mutations, install, uninstall, pumpFrames, resetCounts, localStorage };
}

// Dispatch a synthetic event at target; capture then bubble through ancestors.
export function fire(target, type, init = {}) {
  const event = {
    type, target: init.target ?? target, bubbles: true, cancelable: true, defaultPrevented: false,
    timeStamp: Date.now(), detail: init.detail ?? 1,
    button: init.button ?? 0, buttons: init.buttons ?? 1, pointerId: init.pointerId ?? 1,
    isPrimary: init.isPrimary ?? true, clientX: init.clientX ?? 0, clientY: init.clientY ?? 0,
    ctrlKey: !!init.ctrlKey, shiftKey: !!init.shiftKey, altKey: !!init.altKey, metaKey: !!init.metaKey,
    key: init.key ?? '', code: init.code ?? '', repeat: false, isComposing: false,
    deltaMode: init.deltaMode ?? 0, deltaY: init.deltaY ?? 0, deltaX: init.deltaX ?? 0,
    preventDefault() { this.defaultPrevented = true; },
    stopPropagation() { this._stopPropagation = true; },
    stopImmediatePropagation() { this._stopImmediate = true; }
  };
  target.dispatchEvent(event);
  return event;
}
