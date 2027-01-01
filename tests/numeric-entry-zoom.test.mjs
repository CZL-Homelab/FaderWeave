// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

// graph.mjs reads matchMedia at module load (for reduced-motion). Provide
// the same stub the canvas tests use before importing the parsers, then
// test the pure helpers directly instead of through a DOM.
globalThis.matchMedia = () => ({ matches: false, addEventListener() {}, removeEventListener() {} });
const { parseConsoleZoomPercent } = await import('../apps/console/graph.mjs');
const { parseWorkflowZoomPercent } = await import('../apps/studio/workflow.mjs');

const read = path => readFileSync(new URL(path, import.meta.url), 'utf8');
const graphSrc = read('../apps/console/graph.mjs');
const appSrc = read('../apps/console/app.mjs');
const workflowSrc = read('../apps/studio/workflow.mjs');
// The editor bodies, so contract assertions cannot be satisfied by an
// unrelated mention elsewhere in the file.
const consoleEditor = graphSrc.slice(graphSrc.indexOf('function openZoomEditor()'),
  graphSrc.indexOf("readout.onclick = openZoomEditor;"));
const workflowEditor = workflowSrc.slice(workflowSrc.indexOf('function openZoomEditor()'),
  workflowSrc.indexOf('function screen(e) {'));
const appCommit = appSrc.slice(appSrc.indexOf('function commitZoomPercent'),
  appSrc.indexOf('function zoom(action)'));
const appZoom = appSrc.slice(appSrc.indexOf('function zoom(action)'),
  appSrc.indexOf("document.addEventListener('click'"));

// --- pure parsers: integer percent, domain rejection, never clamping ------

test('console parser accepts integer percents in [25, 200]', () => {
  for (const [raw, expected] of [['25', 25], ['100', 100], ['200', 200], ['150', 150],
    [' 42 ', 42], ['150%', 150], ['+75', 75], [88, 88]]) {
    assert.equal(parseConsoleZoomPercent(raw), expected, JSON.stringify(raw));
  }
});

test('console parser rejects out-of-range and unparsable input as null, never clamps', () => {
  for (const raw of ['24', '201', '0', '-10', '1000', 'loud', '', '   ', '12.5', '150.0',
    '1e2', 'NaN', 'Infinity', '15 0', '150%%', '%', null, undefined, Number.NaN]) {
    assert.equal(parseConsoleZoomPercent(raw), null, JSON.stringify(raw));
  }
  // A clamp would return 25 / 200 here; rejection returns null instead.
  assert.equal(parseConsoleZoomPercent('24'), null);
  assert.equal(parseConsoleZoomPercent('201'), null);
});

test('workflow parser accepts integer percents in [3, 220]', () => {
  for (const [raw, expected] of [['3', 3], ['100', 100], ['220', 220], ['42', 42],
    [' 42 ', 42], ['42%', 42], ['+9', 9], [17, 17]]) {
    assert.equal(parseWorkflowZoomPercent(raw), expected, JSON.stringify(raw));
  }
});

test('workflow parser rejects out-of-range and unparsable input as null, never clamps', () => {
  for (const raw of ['2', '221', '0', '-1', '1000', 'loud', '', '   ', '12.5', '220.5',
    '1e2', 'NaN', 'Infinity', '22 0', '220%%', '%', null, undefined, Number.NaN]) {
    assert.equal(parseWorkflowZoomPercent(raw), null, JSON.stringify(raw));
  }
  assert.equal(parseWorkflowZoomPercent('2'), null);
  assert.equal(parseWorkflowZoomPercent('221'), null);
});

// --- console graph editor ---------------------------------------------------

test('source contract: console helper validates [25, 200] before returning', () => {
  assert.match(graphSrc, /export function parseConsoleZoomPercent\(raw\)/);
  const helper = graphSrc.slice(graphSrc.indexOf('export function parseConsoleZoomPercent'),
    graphSrc.indexOf('// Visibility affects presentation only.'));
  assert.match(helper, /value < 25 \|\| value > 200/);
  assert.match(helper, /return null/);
});

test('source contract: console #zoom readout is a state-mode button with a non-state output', () => {
  assert.match(graphSrc, /state \? `<button type="button" id="zoom"/);
  assert.match(graphSrc, /<output id="zoom">100%<\/output>/);
  // Single click opens the editor; the old unconditional reset is gone.
  assert.match(graphSrc, /readout\.onclick = openZoomEditor;/);
  assert.doesNotMatch(graphSrc, /readout\.onclick = \(\) => zoomAt\(1\)/);
});

test('source contract: console editor is pre-filled from the readout and commits only on Enter', () => {
  assert.ok(consoleEditor.length > 0, 'console openZoomEditor exists');
  assert.match(consoleEditor, /Number\.parseInt\(readout\.textContent, 10\)/);
  assert.match(consoleEditor, /createElement\('input'\)/);
  assert.match(consoleEditor, /className = 'zoom-editor'/);
  assert.match(consoleEditor, /editor\.value = String\(original\)/);
  assert.match(consoleEditor, /readout\.before\(editor\)/);
  assert.match(consoleEditor, /editor\.addEventListener\('blur', \(\) => close\(false\)\)/);
  assert.match(consoleEditor, /event\.key === 'Enter'[\s\S]*close\(true\)/);
  assert.match(consoleEditor, /event\.key === 'Escape'[\s\S]*close\(false\)/);
  // One Enter = one commit: close(true) is the only save path.
  assert.equal((consoleEditor.match(/close\(true\)/g) ?? []).length, 1);
});

test('source contract: console editor rejects before committing and returns focus to the readout', () => {
  const reject = consoleEditor.indexOf('if (pct === null)');
  const commit = consoleEditor.indexOf('applyZoom(target)');
  assert.ok(reject > 0 && commit > reject, 'validation precedes the commit call');
  assert.match(consoleEditor, /const pct = parseConsoleZoomPercent\(raw\)/);
  assert.match(consoleEditor, /readout\.focus\(\{ preventScroll: true \}\)/g);
  // Rejection restores, it does not clamp to a domain edge.
  assert.doesNotMatch(consoleEditor, /Math\.min\(2|Math\.max\(0\.25/);
  // No half-typed write: the editor's own input path never touches zoom.
  assert.doesNotMatch(consoleEditor, /addEventListener\('input'/);
});

test('source contract: console Enter with the unchanged value resets to 100% and IME never commits', () => {
  assert.match(consoleEditor, /const target = pct === original \? 100 : pct;/);
  assert.match(consoleEditor, /event\.isComposing \|\| event\.keyCode === 229/);
  assert.match(graphSrc, /readout\.ondblclick[\s\S]*applyZoom\(100\)/);
});

test('source contract: applyZoom changes scale in place with a camera, renders only without one', () => {
  // Studio camera: zoomAt -> scaled() writes context.zoom in place, so
  // typed values and resets keep the multi-card selection. Plain console
  // mount: fall back to the model.zoom + render() commit.
  assert.match(graphSrc, /function applyZoom\(target\) \{[\s\S]*if \(tools\?\.camera\) \{[\s\S]*zoomAt\(target \/ 100\)[\s\S]*\} else if \(typeof commitZoomPercent === 'function'\) \{[\s\S]*commitZoomPercent\(target\)/);
});

// --- console app commit path ------------------------------------------------

test('source contract: app commitZoomPercent sets model.zoom and renders once, then focuses #zoom', () => {
  assert.ok(appCommit.length > 0, 'commitZoomPercent exists');
  assert.match(appCommit, /model\.zoom = percent \/ 100;/);
  assert.match(appCommit, /render\(\);/);
  assert.ok(appCommit.indexOf('model.zoom = percent / 100;') < appCommit.indexOf('render();'));
  assert.match(appCommit, /\$\('#zoom'\)\?\.focus\(\{ preventScroll: true \}\)/);
  assert.match(appSrc, /mountGraph\(model, select, commitZoomPercent\)/);
});

test('source contract: app zoom() steps are unchanged (0.1 step, 0.25..2 clamp, fit)', () => {
  assert.match(appZoom, /Math\.min\(2, Math\.max\(0\.25, parseInt\(\$\('#zoom'\)\.textContent\) \/ 100 \+ \(action === 'in' \? 0\.1 : -0\.1\)\)/);
  assert.match(appZoom, /action === 'fit' \? 'fit'/);
  assert.match(appZoom, /render\(\);/);
});

// --- workflow editor ---------------------------------------------------------

test('source contract: workflow helper validates [3, 220] before returning', () => {
  assert.match(workflowSrc, /export function parseWorkflowZoomPercent\(raw\)/);
  const helper = workflowSrc.slice(workflowSrc.indexOf('export function parseWorkflowZoomPercent'),
    workflowSrc.indexOf('const coordinate'));
  assert.match(helper, /value < 3 \|\| value > 220/);
  assert.match(helper, /return null/);
});

test('source contract: workflow reset readout shows the live percent and opens an editor', () => {
  assert.match(workflowSrc, /<div class="wf-zoom">[\s\S]*control\('reset','100%'\)/);
  assert.ok(workflowSrc.includes("$('[data-wf=reset]').textContent = Math.round(scale*100)+'%';"), 'live percent assignment');
  assert.match(workflowSrc, /else if \(d\.wf === 'reset'\) openZoomEditor\(\);/);
  assert.match(workflowSrc, /e\.target\?\.matches\?\.\('\[data-wf=reset\]'\) && key==='enter'\) openZoomEditor\(\)/);
});

test('source contract: workflow editor is pre-filled, commits only on Enter, unchanged is a no-op', () => {
  assert.ok(workflowEditor.length > 0, 'workflow openZoomEditor exists');
  assert.match(workflowEditor, /Number\.parseInt\(readout\.textContent, 10\)/);
  assert.match(workflowEditor, /createElement\('input'\)/);
  assert.match(workflowEditor, /className = 'wf-zoom-editor'/);
  assert.match(workflowEditor, /editor\.value = String\(original\)/);
  assert.match(workflowEditor, /readout\.before\(editor\)/);
  assert.match(workflowEditor, /editor\.addEventListener\('blur', \(\) => close\(false\)\)/);
  assert.match(workflowEditor, /event\.key === 'Enter'[\s\S]*close\(true\)/);
  assert.match(workflowEditor, /event\.key === 'Escape'[\s\S]*close\(false\)/);
  assert.equal((workflowEditor.match(/close\(true\)/g) ?? []).length, 1);
  // Unchanged Enter returns before any zoom call: a no-op, not a re-anchor.
  const noop = workflowEditor.indexOf('if (pct === original)');
  const commit = workflowEditor.indexOf('zoom(pct / 100)');
  assert.ok(noop > 0 && commit > noop, 'unchanged check precedes zoom(pct / 100)');
  assert.match(workflowEditor, /const pct = parseWorkflowZoomPercent\(raw\)/);
  assert.match(workflowEditor, /readout\.focus\(\{ preventScroll: true \}\)/g);
  assert.doesNotMatch(workflowEditor, /addEventListener\('input'/);
  assert.doesNotMatch(workflowEditor, /Math\.min\(2\.2|Math\.max\(0\.025/);
});

test('source contract: workflow editor rejects before zooming, IME never commits, zoom domain untouched', () => {
  const reject = workflowEditor.indexOf('if (pct === null)');
  assert.ok(reject > 0 && reject < workflowEditor.indexOf('zoom(pct / 100)'));
  assert.match(workflowEditor, /event\.isComposing \|\| event\.keyCode === 229/);
  assert.match(workflowSrc, /function zoom\(value,x=canvas\.clientWidth\/2,y=canvas\.clientHeight\/2\) \{\n    const next = clamp\(value,0\.025,2\.2\);/);
  // Step factors, fit, wheel and reset behaviour are preserved.
  assert.match(workflowSrc, /case 'in': zoom\(scale\*1\.18\); break;/);
  assert.match(workflowSrc, /case 'out': zoom\(scale\/1\.18\); break;/);
  assert.match(workflowSrc, /case 'reset': zoom\(1\); break;/);
  assert.match(workflowSrc, /case 'fit': fit\(\); break;/);
  assert.match(workflowSrc, /zoom\(scale\*Math\.exp\(-clamp\(e\.deltaY/);
});
