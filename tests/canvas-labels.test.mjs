// SPDX-License-Identifier: AGPL-3.0-only
// Pure Node tests for local canvas aliases and in-place title editing.
import assert from 'node:assert/strict';
import test from 'node:test';
import { cleanLabel, editLabel } from '../apps/studio/canvas-labels.mjs';

function fakeEl(text = '') {
  const listeners = new Map();
  const attrs = new Map();
  const el = {
    textContent: text,
    focused: false,
    focusCalls: 0,
    blurCalls: 0,
    addEventListener(type, fn, options) {
      const capture = typeof options === 'boolean' ? options : !!options?.capture;
      if (!listeners.has(type)) listeners.set(type, []);
      listeners.get(type).push({ fn, capture });
    },
    removeEventListener(type, fn, options) {
      const capture = typeof options === 'boolean' ? options : !!options?.capture;
      listeners.set(type, (listeners.get(type) ?? []).filter(row => row.fn !== fn || row.capture !== capture));
    },
    getAttribute(name) { return attrs.has(name) ? attrs.get(name) : null; },
    setAttribute(name, value) { attrs.set(name, String(value)); },
    removeAttribute(name) { attrs.delete(name); },
    focus() { el.focused = true; el.focusCalls++; },
    blur() {
      if (!el.focused) return;
      el.focused = false;
      el.blurCalls++;
      el.fire('blur');
    },
    count(type) { return (listeners.get(type) ?? []).length; },
    fire(type, init = {}) {
      const event = {
        type,
        key: init.key,
        keyCode: init.keyCode ?? 0,
        isComposing: !!init.isComposing,
        inputType: init.inputType,
        clipboardData: init.clipboardData,
        stopped: false,
        prevented: false,
        stopPropagation() { event.stopped = true; },
        stopImmediatePropagation() { event.stopped = true; },
        preventDefault() { event.prevented = true; },
      };
      for (const { fn } of [...(listeners.get(type) ?? [])]) fn(event);
      return event;
    },
  };
  return el;
}

test('cleanLabel keeps a bounded, normalized local alias', () => {
  assert.equal(cleanLabel(''), '');
  for (const bad of [undefined, null, 0, false, {}, [], () => {}]) assert.equal(cleanLabel(bad), '');

  assert.equal(cleanLabel('  混音 A  '), '混音 A');
  assert.equal(cleanLabel('  a\n\tb\u00a0c  '), 'a b c');
  assert.equal(cleanLabel('e\u0301'), 'é');
  assert.equal(cleanLabel('中\u200B文\u202E通道'), '中文通道');
  assert.equal(cleanLabel('A_B + C·D (E) （F） & G-H'), 'A_B + C·D (E) （F） & G-H');
  assert.equal(cleanLabel('x/y\\z: "q" \'r\''), 'xyz q r');
  assert.equal(cleanLabel('a<b>c</b>'), 'abcb');
  assert.equal(cleanLabel('😀 ok!'), 'ok');

  assert.equal(cleanLabel('a'.repeat(40)), 'a'.repeat(36));
  assert.equal(cleanLabel('你'.repeat(40)), '你'.repeat(36));
  assert.equal(cleanLabel('a'.repeat(35) + ' bc'), 'a'.repeat(35));
  assert.equal(cleanLabel(cleanLabel('  中文 Ali\u200Bce  ')), cleanLabel('  中文 Ali\u200Bce  '));
});

test('cleanLabel strips markup, controls, bidi and path separators', () => {
  const dirty = '\u202E<b onclick="x">../../A\u0000B</b>';
  const clean = cleanLabel(dirty);
  assert.doesNotMatch(clean, /[<>\u0000-\u001f\u007f\u202E"'\\]/);
  assert.equal(clean.includes('/'), false);
  assert.equal(clean.includes('&lt;'), false);
  assert.equal(cleanLabel('<img src=x onerror=alert(1)>').includes('='), false);
});

test('editLabel saves on Enter and blur, and cancels on Escape', () => {
  const el = fakeEl('旧名');
  const saved = [];
  const cancel = editLabel({ el, value: '旧名', zh: true, commit: value => saved.push(value) });
  assert.equal(typeof cancel, 'function');
  assert.equal(el.getAttribute('contenteditable'), 'true');
  assert.equal(el.getAttribute('role'), 'textbox');
  assert.match(el.getAttribute('aria-label'), /Enter/);
  assert.match(el.getAttribute('aria-label'), /Esc/);
  el.textContent = '  新 名  ';
  const enter = el.fire('keydown', { key: 'Enter' });
  assert.equal(enter.prevented, true);
  assert.equal(enter.stopped, true);
  assert.deepEqual(saved, ['新 名']);
  assert.equal(el.textContent, '新 名');
  assert.equal(el.getAttribute('contenteditable'), null);
  assert.equal(el.getAttribute('role'), null);
  assert.equal(el.getAttribute('aria-label'), null);
  assert.equal(el.count('keydown'), 0);
  el.fire('blur');
  assert.deepEqual(saved, ['新 名']);

  const second = fakeEl('通道 1');
  second.setAttribute('role', 'group');
  second.setAttribute('aria-label', '原标签');
  const cancelled = [];
  editLabel({ el: second, value: '通道 1', zh: false, commit: value => cancelled.push(value) });
  assert.match(second.getAttribute('aria-label'), /Esc/);
  second.textContent = 'changed';
  const esc = second.fire('keydown', { key: 'Escape' });
  assert.equal(esc.prevented, true);
  assert.equal(second.textContent, '通道 1');
  assert.equal(second.getAttribute('role'), 'group');
  assert.equal(second.getAttribute('aria-label'), '原标签');
  assert.deepEqual(cancelled, []);
  second.fire('blur');
  assert.deepEqual(cancelled, []);

  const third = fakeEl('卡 A');
  const blurred = [];
  editLabel({ el: third, value: '卡 A', commit: value => blurred.push(value) });
  third.textContent = '  卡 B  ';
  third.fire('blur');
  assert.deepEqual(blurred, ['卡 B']);

  const same = [];
  const fourth = fakeEl('保持');
  editLabel({ el: fourth, value: '保持', commit: value => same.push(value) });
  fourth.fire('keydown', { key: 'Enter' });
  assert.deepEqual(same, []);

  const cleared = [];
  const fifth = fakeEl('别名');
  editLabel({ el: fifth, value: '别名', commit: value => cleared.push(value) });
  fifth.textContent = '   ';
  fifth.fire('keydown', { key: 'Enter' });
  assert.deepEqual(cleared, ['']);
  assert.equal(fifth.textContent, '');

  const fallback = fakeEl('分组 2');
  const names = [];
  editLabel({ el: fallback, value: '', commit: value => names.push(value) });
  assert.equal(fallback.textContent, '分组 2');
  fallback.textContent = '主输出';
  fallback.fire('keydown', { key: 'Enter' });
  assert.deepEqual(names, ['主输出']);
});

test('editLabel guards IME composition and keeps host shortcuts out', () => {
  const el = fakeEl('名称');
  const saved = [];
  editLabel({ el, value: '名称', commit: value => saved.push(value) });
  el.textContent = '昵称';
  el.fire('compositionstart');
  const composing = el.fire('keydown', { key: 'Enter', isComposing: true });
  assert.equal(composing.prevented, false);
  assert.equal(composing.stopped, true);
  assert.deepEqual(saved, []);
  const legacy = el.fire('keydown', { key: 'Enter', keyCode: 229 });
  assert.equal(legacy.prevented, false);
  assert.deepEqual(saved, []);
  el.fire('compositionend');
  el.fire('input');
  const enter = el.fire('keydown', { key: 'Enter' });
  assert.equal(enter.prevented, true);
  assert.deepEqual(saved, ['昵称']);

  const other = fakeEl('名称');
  editLabel({ el: other, value: '名称', commit() {} });
  const f8 = other.fire('keydown', { key: 'F8' });
  assert.equal(f8.stopped, false);
  assert.equal(f8.prevented, false);
  assert.equal(other.fire('dblclick').stopped, true);
  assert.equal(other.fire('pointerdown').stopped, true);
  assert.equal(other.fire('contextmenu').stopped, true);
  const drop = other.fire('drop');
  assert.equal(drop.stopped, true);
  assert.equal(drop.prevented, true);
  const newline = other.fire('beforeinput', { inputType: 'insertParagraph' });
  assert.equal(newline.prevented, true);
  assert.equal(other.textContent, '名称');
});

test('editLabel cleans up on abort and ignores reentrant or pre-aborted edits', () => {
  const el = fakeEl('原标签');
  const controller = new AbortController();
  const saved = [];
  editLabel({ el, value: '原标签', zh: true, commit: value => saved.push(value), signal: controller.signal });
  el.textContent = '临时';
  controller.abort();
  assert.equal(el.textContent, '原标签');
  assert.equal(el.getAttribute('contenteditable'), null);
  assert.equal(el.count('keydown'), 0);
  el.fire('keydown', { key: 'Enter' });
  assert.deepEqual(saved, []);

  const dead = fakeEl('保留');
  const pre = new AbortController();
  pre.abort();
  const noop = editLabel({ el: dead, value: '保留', commit() {}, signal: pre.signal });
  assert.equal(typeof noop, 'function');
  assert.equal(dead.getAttribute('contenteditable'), null);
  assert.equal(dead.count('keydown'), 0);

  const twice = fakeEl('A');
  const first = editLabel({ el: twice, value: 'A', commit() {} });
  const second = editLabel({ el: twice, value: 'A', commit() {} });
  assert.equal(typeof second, 'function');
  twice.textContent = 'B';
  second();
  assert.equal(twice.textContent, 'B');
  first();
  assert.equal(twice.textContent, 'A');
  assert.equal(twice.getAttribute('contenteditable'), null);

  assert.equal(typeof editLabel(), 'function');
  assert.equal(typeof editLabel({ el: null }), 'function');
  assert.equal(typeof editLabel({ el: { textContent: 'x' } }), 'function');
});
