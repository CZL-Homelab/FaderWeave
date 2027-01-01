// SPDX-License-Identifier: AGPL-3.0-only
import { faderDb, faderPosition } from '../../packages/routes/mix.mjs';

// Direct numeric entry for native range inputs. The slider stays; the
// displayed value becomes editable. The "fader" format edits dB while the
// range itself encodes skewed fader position 0..1000 (faderDb/faderPosition).
// Commit reuses the range's own
// 'input' + 'change' events, so existing preview/undo handling applies
// exactly once and half-typed values never reach the mix.
//
// Usage: mark a range with data-numeric and data-numeric-format
// ("db" | "plain" | "pan" | "fader"), then call bindNumericEntries(root) after
// the markup is in the document. An optional data-numeric-hint gives the
// full aria-label suffix (e.g. " · 编辑数值"); the default is
// " · edit value". Disabled ranges get no entry. Rebinding
// an already-bound input is a no-op.

const formats = {
  // -60..12 dB, step-aware display like the rest of the console.
  db: { text: value => (value <= -60 ? '−∞' : String(value)) + ' dB' },
  // Bare number, step-aware (range step decides precision).
  plain: { text: value => String(value) },
  // -100..100 pan, shown as L/C/R like console side().
  pan: {
    text: value => value === 0 ? 'C' : value < 0 ? 'L' + Math.abs(value) : 'R' + value
  },
  // Vertical console fader: the range holds skewed position 0..1000, so
  // display and edit the dB value instead. Domain is the dB range, not the
  // position range; out-of-domain input is rejected, never clamped.
  // The 0..1000 position cannot represent every 0.1 dB (e.g. -59.9 and
  // -59.8 both round to position 0, i.e. -60/-inf), so an exact commit
  // carries the snapped dB in data-numeric-exact for the edit handler;
  // the slider only shows the nearest position. syncValues writes the
  // authoritative model gain to data-numeric-db for display.
  fader: {
    text: value => (value <= -60 ? '−∞' : String(value)) + ' dB',
    valueOf: input => input.dataset.numericDb !== undefined ?
      Number(input.dataset.numericDb) : faderDb((+input.valueAsNumber || 0) / 1000),
    domain: [-60, 12],
    snap: value => Math.round(value * 10) / 10,
    exact: true,
    toPosition: value => Math.round(faderPosition(value) * 1000)
  }
};

function snap(value, input) {
  const min = Number(input.min), max = Number(input.max), step = Number(input.step);
  let next = Math.max(min, Math.min(max, value));
  if (Number.isFinite(step) && step > 0)
    next = min + Math.round((next - min) / step) * step;
  // Avoid binary float dust (e.g. 0.30000000000000004) in the stored value.
  const digits = String(step).includes('.') ? String(step).split('.')[1].length : 0;
  return Number(next.toFixed(Math.max(digits, 6)));
}

function parse(raw) {
  const text = String(raw).trim().replace(',', '.').replace(/[−–]/g, '-')
    .replace(/\s*(dB|db|%)$/, '');
  if (!/^[+-]?(?:\d+\.?\d*|\.\d+)$/.test(text)) return NaN;
  return Number(text);
}

const handles = new Set();

export function bindNumericEntries(root) {
  if (!root?.querySelectorAll) return [];
  const bound = [];
  for (const input of root.querySelectorAll('input[type="range"][data-numeric]')) {
    if (input.dataset.numericBound) continue;
    input.dataset.numericBound = 'true';
    const handle = enhance(input);
    handles.add(handle);
    bound.push(handle);
  }
  return bound;
}

// Re-sync every bound entry after code writes input.value directly
// (console syncValues). Slider drags already fire 'input'.
export function refreshNumericEntries(root) {
  for (const handle of handles)
    if (!root || root.contains(handle.input)) handle.refresh();
}

function enhance(input) {
  const format = formats[input.dataset.numericFormat] ?? formats.plain;
  const entry = document.createElement('button');
  entry.type = 'button';
  entry.className = 'numeric-entry';
  entry.dataset.numericEntryFor = '';
  const hint = () => input.getAttribute('data-numeric-hint') || ' · edit value';
  entry.setAttribute('aria-label', (input.getAttribute('aria-label') ?? '') + hint());
  input.after(entry);

  // Own-property check: every object inherits Object.prototype.valueOf.
  const currentValue = () => Object.hasOwn(format, 'valueOf') ? format.valueOf(input) : input.valueAsNumber;
  const refresh = () => {
    if (input.disabled) { entry.hidden = true; return; }
    entry.hidden = false;
    entry.textContent = format.text(currentValue());
    entry.setAttribute('aria-label', (input.getAttribute('aria-label') ?? '') +
      ' · ' + entry.textContent + hint());
  };
  refresh();
  // Keep the entry in sync when the value changes from the slider or from
  // a re-render that writes input.value directly.
  new MutationObserver(refresh).observe(input, { attributes: true, attributeFilter: ['value', 'disabled'] });
  input.addEventListener('input', refresh);

  let editor = null;
  function close(save) {
    if (!editor) return;
    const field = editor;
    editor = null;
    field.remove();
    entry.hidden = false;
    if (!save) { refresh(); input.focus({ preventScroll: true }); return; }
    const value = parse(field.value);
    const [lo, hi] = format.domain ?? [Number(input.min), Number(input.max)];
    if (!Number.isFinite(value) || value < lo || value > hi) {
      // Out of range or unparsable: restore the slider's value, never clamp
      // a typo silently. The range keeps its previous state.
      refresh();
      input.focus({ preventScroll: true });
      return;
    }
    const snapped = format.snap ? format.snap(value) : value;
    if (format.exact) {
      // Commit the exact 0.1 dB value; the slider position is only an
      // approximation (see the fader format note). The edit handler
      // consumes data-numeric-exact once, then syncValues refreshes the
      // display from the model gain.
      if (snapped !== currentValue()) {
        input.value = String(format.toPosition(snapped));
        input.dataset.numericExact = String(snapped);
        input.dispatchEvent(new Event('input', { bubbles: true }));
        input.dispatchEvent(new Event('change', { bubbles: true }));
      }
    } else {
      const next = format.toInput ? format.toInput(snapped) : snap(snapped, input);
      if (next !== input.valueAsNumber) {
        input.value = String(next);
        input.dispatchEvent(new Event('input', { bubbles: true }));
        input.dispatchEvent(new Event('change', { bubbles: true }));
      }
    }
    refresh();
    input.focus({ preventScroll: true });
  }
  entry.addEventListener('click', () => {
    if (input.disabled || editor) return;
    entry.hidden = true;
    editor = document.createElement('input');
    editor.type = 'text';
    editor.className = 'numeric-editor';
    editor.inputMode = 'decimal';
    editor.autocomplete = 'off';
    editor.spellcheck = false;
    editor.setAttribute('aria-label', input.getAttribute('aria-label') ?? '');
    editor.value = String(currentValue());
    entry.after(editor);
    editor.focus({ preventScroll: true });
    editor.select();
    editor.addEventListener('keydown', event => {
      // Never commit mid-IME-composition: the candidate is not yet text.
      if (event.isComposing || event.keyCode === 229) return;
      if (event.key === 'Enter' || event.key === 'Escape') {
        event.preventDefault();
        event.stopPropagation();
        close(event.key === 'Enter');
      }
    });
    editor.addEventListener('blur', () => close(true));
  });
  return { input, entry, refresh, destroy() {
    handles.delete(this);
    input.dataset.numericBound = '';
    editor?.remove(); editor = null;
    entry.remove();
  } };
}
