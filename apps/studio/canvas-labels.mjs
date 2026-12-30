// SPDX-License-Identifier: AGPL-3.0-only
// Local canvas aliases only. A label is display text persisted beside local
// layout and styles; it never changes an effect, channel, group, device,
// binding, scene or route identity.

const MAX_LABEL = 36;
const active = new WeakSet();
const noop = () => {};

// Keep an alias on one short, inert line. The allowlist matches the existing
// group-title rules: letters, marks, numbers and a few harmless separators.
// Format/control characters, markup, paths and bidirectional overrides vanish.
export function cleanLabel(text) {
  if (typeof text !== 'string') return '';
  const safe = text.normalize('NFC')
    .replace(/\p{Cf}+/gu, '')
    .replace(/[\s\p{Cc}]+/gu, ' ')
    .replace(/[^\p{L}\p{M}\p{N} ._+·()（）&-]/gu, '')
    .replace(/ {2,}/g, ' ')
    .trim();
  return [...safe].slice(0, MAX_LABEL).join('').trim();
}

function selectContents(el, end = false) {
  try {
    const doc = el.ownerDocument;
    const selection = doc?.getSelection?.();
    if (!selection || typeof doc.createRange !== 'function') return;
    const range = doc.createRange();
    range.selectNodeContents(el);
    if (end) range.collapse(false);
    selection.removeAllRanges();
    selection.addRange(range);
  } catch { /* Selection is optional for a detached title. */ }
}

// Edit the original title strong/span in place. Enter and blur save the
// cleaned alias through commit(next) only when it changed; Escape, abort or
// the returned cancel function restore the original text and attributes.
// Every listener belongs to this edit and is removed exactly once, so a
// remount or abort cannot leak keyboard handlers or steal host shortcuts.
export function editLabel({ el, value, zh = false, commit, signal } = {}) {
  if (!el || typeof el !== 'object' || typeof el.textContent !== 'string' ||
      typeof el.addEventListener !== 'function' || active.has(el)) return noop;
  if (signal?.aborted) return noop;
  const open = el.getAttribute?.('contenteditable');
  if (open === 'true' || open === 'plaintext-only' || el.isContentEditable) return noop;

  const before = el.textContent;
  const initial = cleanLabel(typeof value === 'string' ? value : before) || cleanLabel(before);
  const hint = zh
    ? '编辑名称，按 Enter 保存，按 Esc 取消'
    : 'Edit name. Press Enter to save, Esc to cancel.';
  const attrs = [
    ['contenteditable', 'true'],
    ['role', 'textbox'],
    ['aria-label', hint],
    ['aria-multiline', 'false'],
    ['aria-keyshortcuts', 'Enter Escape'],
    ['spellcheck', 'false'],
  ];
  const previous = attrs.map(([name]) => [name, el.getAttribute?.(name) ?? null]);
  const disposers = [];
  let composing = false;
  let done = false;

  function listen(type, fn, capture = true) {
    el.addEventListener(type, fn, capture);
    disposers.push(() => el.removeEventListener?.(type, fn, capture));
  }

  function clampText() {
    if (typeof el.textContent !== 'string') return;
    const chars = [...el.textContent];
    if (chars.length <= MAX_LABEL) return;
    el.textContent = chars.slice(0, MAX_LABEL).join('');
    selectContents(el, true);
  }

  function insertPlain(raw) {
    const text = raw.replace(/\r\n?|\n/g, ' ');
    const doc = el.ownerDocument;
    const selection = doc?.getSelection?.();
    if (doc && selection && selection.rangeCount > 0 &&
        typeof doc.createTextNode === 'function' && typeof el.contains === 'function') {
      const range = selection.getRangeAt(0);
      if (el.contains(range.commonAncestorContainer)) {
        range.deleteContents();
        const node = doc.createTextNode(text);
        range.insertNode(node);
        range.setStartAfter(node);
        range.collapse(true);
        selection.removeAllRanges();
        selection.addRange(range);
        clampText();
        return;
      }
    }
    el.textContent = (el.textContent ?? '') + text;
    clampText();
  }

  function finish(save) {
    if (done) return;
    done = true;
    const next = save ? cleanLabel(el.textContent) : before;
    for (const dispose of disposers.splice(0)) dispose();
    active.delete(el);
    for (const [name, old] of previous) {
      if (old === null) el.removeAttribute?.(name);
      else el.setAttribute?.(name, old);
    }
    el.textContent = save ? next : before;
    const doc = el.ownerDocument;
    if (doc?.activeElement === el && typeof el.blur === 'function') el.blur();
    if (save && next !== initial && typeof commit === 'function') commit(next);
  }

  active.add(el);
  for (const [name, next] of attrs) el.setAttribute?.(name, next);
  el.textContent = initial;

  listen('keydown', e => {
    // Preserve the local mute shortcut; every other key stays in the editor.
    if (e.key === 'F8') return;
    e.stopPropagation?.();
    if (e.isComposing || e.keyCode === 229) return;
    if (e.key === 'Enter') {
      e.preventDefault?.();
      finish(true);
      el.closest?.('.viewport')?.focus({preventScroll:true});
    } else if (e.key === 'Escape') {
      e.preventDefault?.();
      finish(false);
      el.closest?.('.viewport')?.focus({preventScroll:true});
    }
  });
  listen('keyup', e => e.stopPropagation?.());
  listen('blur', () => finish(true));
  listen('compositionstart', () => { composing = true; });
  listen('compositionend', () => { composing = false; });
  listen('beforeinput', e => {
    if (e.inputType === 'insertParagraph' || e.inputType === 'insertLineBreak') {
      e.preventDefault?.();
      e.stopPropagation?.();
    }
  });
  listen('input', () => { if (!composing) clampText(); });
  listen('paste', e => {
    e.preventDefault?.();
    e.stopPropagation?.();
    const text = e.clipboardData?.getData?.('text/plain') ?? '';
    if (text) insertPlain(text);
  });
  const stop = e => e.stopPropagation?.();
  for (const type of ['pointerdown', 'mousedown', 'click', 'dblclick',
    'contextmenu', 'wheel', 'cut', 'copy']) listen(type, stop);
  listen('dragstart', e => { e.stopPropagation?.(); e.preventDefault?.(); });
  listen('drop', e => { e.stopPropagation?.(); e.preventDefault?.(); });

  const onAbort = () => finish(false);
  if (signal) {
    signal.addEventListener('abort', onAbort, { once: true });
    disposers.push(() => signal.removeEventListener('abort', onAbort));
  }

  el.focus?.({ preventScroll: true });
  selectContents(el);
  return () => finish(false);
}
