// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';

const theme = await readFile(new URL('../apps/console/theme.js', import.meta.url), 'utf8');

test('bypass opacity readout opens a direct percent editor', () => {
  assert.match(theme, /<input id="bypass-opacity" type="range" min="10" max="60">/);
  assert.match(theme, /function openOpacityEditor\(\)/);
  assert.match(theme, /readout\.replaceWith\(editor\)/);
  assert.match(theme, /editor\.value=String\(opacity\.value\)/);
  assert.match(theme, /inputMode='numeric'/);
});

test('editor commits only in-range integers through the preview path', () => {
  assert.match(theme, /Number\.isInteger\(value\) && value>=10 && value<=60/);
  assert.match(theme, /opacity\.value=String\(value\)/);
  // Same bubbling input as a drag, so panel.oninput previews exactly once.
  assert.match(theme, /opacity\.dispatchEvent\(new Event\('input',\{bubbles:true\}\)\)/);
  // Out-of-range or unparsable input falls through without writing.
  assert.doesNotMatch(theme, /Math\.(min|max)\(60,Math\.(min|max)\(10/);
});

test('editor cancels on Escape and blur, and never commits mid-IME', () => {
  assert.match(theme, /event\.key==='Enter'.*close\(true\)/s);
  assert.match(theme, /event\.key==='Escape'.*close\(false\)/s);
  assert.match(theme, /editor\.addEventListener\('blur',\(\)=>close\(false\)\)/);
  assert.match(theme, /event\.isComposing \|\| event\.keyCode===229/);
  // The readout itself is keyboard-openable (Enter/Space).
  assert.match(theme, /readout\.onkeydown/);
});

test('the draft stays local until Apply, as before', () => {
  assert.match(theme, /editor\.replaceWith\(readout\)/);
  assert.match(theme, /panel\.querySelector\('\[data-bypass-apply\]'\)\.onclick/);
  assert.match(theme, /localStorage\.setItem\(bypassKey,JSON\.stringify\(bypass\)\)/);
});
