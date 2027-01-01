// SPDX-License-Identifier: AGPL-3.0-only
// Direct numeric entry for native range inputs. The slider stays; the
// displayed value becomes editable. Commit reuses the range's own
// 'input' + 'change' events, so existing preview/undo handling applies
// exactly once and half-typed values never reach the mix.
//
// Usage: mark a range with data-numeric and data-numeric-format
// ("db" | "plain" | "pan"), then call bindNumericEntries(root) after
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

  const refresh = () => {
    if (input.disabled) { entry.hidden = true; return; }
    entry.hidden = false;
    entry.textContent = format.text(input.valueAsNumber);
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
    if (!save) { refresh(); return; }
    const value = parse(field.value);
    if (!Number.isFinite(value) || value < Number(input.min) || value > Number(input.max)) {
      // Out of range or unparsable: restore the slider's value, never clamp
      // a typo silently. The range keeps its previous state.
      refresh();
      input.focus({ preventScroll: true });
      return;
    }
    const next = snap(value, input);
    if (next !== input.valueAsNumber) {
      input.value = String(next);
      input.dispatchEvent(new Event('input', { bubbles: true }));
      input.dispatchEvent(new Event('change', { bubbles: true }));
    }
    refresh();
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
    editor.value = String(input.valueAsNumber);
    entry.after(editor);
    editor.focus({ preventScroll: true });
    editor.select();
    editor.addEventListener('keydown', event => {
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
