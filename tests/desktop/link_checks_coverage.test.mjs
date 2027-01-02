// SPDX-License-Identifier: AGPL-3.0-only
// Static regression for the studio CI hole: the link-visibility and
// link-render-mode browser checks used to be reachable only through
// opt-in CLI flags and never ran under `npm run test:studio`. Keep the
// default run wired to all three fresh-page checks. Pure Node, no browser.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFile } from 'node:fs/promises';

const source = await readFile(new URL('./browser.mjs', import.meta.url), 'utf8');
const checks = [
  ['anchoredDraftChecks', 'anchored draft checks'],
  ['resetViewChecks', 'reset view checks'],
  ['moveSelectionChecks', 'move selection checks'],
  ['linkVisibilityChecks', 'link visibility checks'],
  ['linkVisibilityCountChecks', 'link visibility hidden-count checks'],
  ['linkRenderModesChecks', 'link render modes checks'],
];

test('default studio browser suite runs canvas interaction regression checks', () => {
  const start = source.indexOf('async function run()');
  const end = source.indexOf("try {\n  if (process.argv.includes('--imports-only'))");
  assert.ok(start >= 0 && end > start, 'run() boundaries exist');
  const run = source.slice(start, end);
  const marker = "console.log('START saved mute identity checks')";
  const defaultSuite = run.slice(run.indexOf(marker));
  assert.ok(run.includes(marker), 'default suite marker exists');
  for (const [fn, label] of checks) {
    assert.match(source, new RegExp(`import \\{ ${fn} \\} from '\\./`), fn + ' is imported');
    assert.ok(defaultSuite.includes(`console.log('START ${label}');`), label + ' START log');
    assert.ok(defaultSuite.includes(`await ${fn}(await create());`), label + ' default call');
    assert.ok(defaultSuite.includes(`console.log('PASS ${label}');`), label + ' PASS log');
  }
});
