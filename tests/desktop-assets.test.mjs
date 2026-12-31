// SPDX-License-Identifier: AGPL-3.0-only
// The desktop bundle is a closed set of embedded resources: every static
// relative import or re-export inside the generated JavaScript must resolve to
// another embedded asset served under the browser path and MIME the host
// declares. A manifest omission does not fail the build; it fails the running
// bootstrap with an aborted request. These checks parse the generated
// assets.hpp and .bin bodies only - no server, no directory auto-scan.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { posix } from 'node:path';

const builder = fileURLToPath(new URL('../scripts/desktop-assets.mjs', import.meta.url));
const repoRoot = new URL('../', import.meta.url);
const mimes = { '.mjs':'text/javascript', '.js':'text/javascript', '.css':'text/css', '.svg':'image/svg+xml', '.html':'text/html' };

// Narrow scanner: line-initial static module edges only. Dynamic import(),
// path-like strings, comments and UI text never start a line with import or
// export followed by a quoted relative specifier, so they cannot match.
const staticPatterns = [
  /^\s*import\b[^\n]*?\bfrom\s*['"](\.[^'"\n]*)['"]/gm,
  /^\s*import\s*['"](\.[^'"\n]*)['"]/gm,
  /^\s*export\b[^\n]*?\bfrom\s*['"](\.[^'"\n]*)['"]/gm
];
function staticSpecifiers(source) {
  const found = new Set();
  for (const pattern of staticPatterns)
    for (const match of source.matchAll(pattern)) found.add(match[1]);
  return [...found].sort();
}

function generate(t) {
  const work = mkdtempSync(join(tmpdir(), 'fw-desktop-assets-'));
  t.after(() => rmSync(work, { force:true, recursive:true }));
  execFileSync(process.execPath, [builder], {
    cwd:work, windowsHide:true, encoding:'utf8', timeout:60000,
    env:{ ...process.env, FW_BUILD_CHANNEL:'development' }
  });
  const hpp = readFileSync(join(work, 'resources', 'assets.hpp'), 'utf8');
  const entries = [...hpp.matchAll(/\{L"([^"]*)", L"([^"]+)", (\d+)\}/g)]
    .map(([, path, mime, id]) => ({ path, mime, id:Number(id) }));
  assert.ok(entries.length > 90, 'the generated bundle table parses');
  const body = asset => readFileSync(join(work, 'resources', asset.id + '.bin'), 'utf8');
  return { entries, byPath:new Map(entries.map(e => [e.path, e])), body };
}

test('the dependency scanner sees static module edges only', () => {
  const source = [
    "import { a } from './real.mjs';",
    "import './side-effect.css';",
    "export { b } from './reexport.mjs';",
    "const lazy = () => import('./dynamic.mjs');",
    "const text = \"moved from './not-a-module.mjs'\";",
    "// import { c } from './commented.mjs';",
    "const rows = Array.from('./still-not.mjs');"
  ].join('\n');
  assert.deepEqual(staticSpecifiers(source),
    ['./real.mjs', './reexport.mjs', './side-effect.css']);
});

test('every embedded module static import stays inside the closed bundle', t => {
  const { entries, byPath, body } = generate(t);
  const missing = [];
  let edges = 0;
  for (const asset of entries.filter(e => /\.(mjs|js)$/.test(e.path))) {
    for (const spec of staticSpecifiers(body(asset))) {
      edges++;
      const target = posix.normalize(posix.join(posix.dirname(asset.path), spec));
      const entry = byPath.get(target);
      if (!entry) { missing.push(asset.path + ' -> ' + spec + ' (' + target + ')'); continue; }
      const expected = mimes[target.slice(target.lastIndexOf('.'))];
      if (expected && entry.mime !== expected)
        missing.push(target + ' served as ' + entry.mime + ', expected ' + expected);
    }
  }
  assert.ok(edges > 50, 'the scanner found the static edges of the bundle');
  assert.deepEqual(missing, [], 'static imports must resolve to embedded assets');
});

test('the canvas render budget module ships with its importer edge', t => {
  const { byPath, body } = generate(t);
  const budget = byPath.get('/apps/studio/canvas-render-budget.mjs');
  assert.ok(budget, 'canvas-render-budget.mjs is embedded');
  assert.equal(budget.mime, 'text/javascript');
  assert.equal(body(budget),
    readFileSync(new URL('apps/studio/canvas-render-budget.mjs', repoRoot), 'utf8').replaceAll('\r\n', '\n'));
  const board = byPath.get('/apps/studio/canvas-board.mjs');
  assert.ok(board, 'canvas-board.mjs is embedded');
  assert.ok(staticSpecifiers(body(board)).includes('./canvas-render-budget.mjs'),
    'the static importer edge that aborted the bootstrap is inside the bundle');
});
