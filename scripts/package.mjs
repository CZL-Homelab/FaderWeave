// SPDX-License-Identifier: AGPL-3.0-only
// Build from a reviewed commit. A local session, installed dependency or
// earlier build in the checkout must never enter a distribution archive.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync, utimesSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { buildDemo } from './build-demo.mjs';

const cwd = fileURLToPath(new URL('../', import.meta.url));
const run = (command, args) => execFileSync(command, args, {
  cwd, maxBuffer: 16 * 1024 * 1024, windowsHide: true
});
const git = (...args) => run('git', ['-c', 'core.fsmonitor=false', ...args]).toString().trimEnd();
const sha256 = data => createHash('sha256').update(data).digest('hex');
const read = file => readFileSync(new URL('../' + file, import.meta.url));

if (git('status', '--porcelain', '--untracked-files=no')) {
  throw Error('Commit the reviewed changes first. Packaging reads HEAD.');
}
const revision = git('rev-parse', 'HEAD');
const { version } = JSON.parse(git('show', 'HEAD:package.json'));
if (!/^\d+\.\d+\.\d+(?:-[a-z0-9.-]+)?$/i.test(version)) throw Error('Invalid version');
const entries = git('ls-tree', '-r', '-z', 'HEAD').split('\0').filter(Boolean);
if (!entries.every(entry => /^100(644|755) blob [a-f0-9]+\t/.test(entry))) {
  throw Error('Review symlinks or submodules before packaging.');
}
const prefix = 'FaderWeave/';
const files = entries.map(entry => prefix + entry.slice(entry.indexOf('\t') + 1));
console.log(run(process.execPath, ['scripts/check.mjs', '--staged']).toString().trim());
const html = await buildDemo();
const when = new Date(Number(git('show', '-s', '--format=%ct', 'HEAD')) * 1000);
utimesSync(html, when, when);
const demo = 'FaderWeave-Demo.html';
const bundle = 'FaderWeave-' + version + '-Windows.zip';
const archive = 'dist/' + bundle;
git('archive', '--format=zip', '--prefix=' + prefix, '--output=' + archive,
  '--add-file=dist/' + demo, revision);

const windows = process.platform === 'win32';
const listing = windows ? run('tar.exe', ['-tf', archive]) : run('unzip', ['-Z1', archive]);
const actual = listing.toString().split(/\r?\n/).filter(name => name && !name.endsWith('/'));
const expected = [...files, prefix + demo];
if (new Set(expected).size !== expected.length ||
    JSON.stringify(actual.sort()) !== JSON.stringify(expected.sort())) throw Error('Unexpected ZIP contents');
const embedded = windows ? run('tar.exe', ['-xOf', archive, prefix + demo])
  : run('unzip', ['-p', archive, prefix + demo]);
if (!embedded.equals(read('dist/' + demo))) throw Error('Mismatched demo in ZIP');
const sums = [demo, bundle].map(file => sha256(read('dist/' + file)) + '  ' + file).join('\n') + '\n';
writeFileSync(new URL('../dist/SHA256SUMS.txt', import.meta.url), sums);
console.log('Verified ' + expected.length + ' files from ' + revision + '\n' + sums);
