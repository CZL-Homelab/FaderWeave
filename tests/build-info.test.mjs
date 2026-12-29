// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import manifest from '../package.json' with { type:'json' };
import lock from '../package-lock.json' with { type:'json' };
import { buildInfo, versionOf } from '../scripts/build-info.mjs';

test('Only matching root versions can ship in a native package',()=>{
  assert.equal(versionOf(manifest,lock),manifest.version);
  assert.throws(()=>versionOf(manifest,{...lock,version:'0.0.0'}));
  assert.throws(()=>versionOf(manifest,{...lock,packages:{}}));
  for (const version of ['1.2','1.2.65536','01.2.3','1.2.3-dev"','1.2.3/path',null])
    assert.throws(()=>versionOf({version}));
});

function temporary(t) {
  const path = mkdtempSync(join(tmpdir(),'fw-build-info-'));
  t.after(()=>rmSync(path,{force:true,recursive:true}));
  return path;
}

test('Local, changed and archived sources cannot silently inherit a preview or a different commit',t=>{
  const work = temporary(t);
  const root = join(work,'source');
  mkdirSync(join(root,'scripts'),{recursive:true});
  for (const file of ['package.json','.gitattributes'])
    copyFileSync(new URL('../'+file,import.meta.url),join(root,file));
  writeFileSync(join(root,'scripts/archive-commit.txt'),'$Format:%H$\n');
  const git = (...args)=>execFileSync('git',['-c','core.hooksPath='+join(work,'no-hooks'),
    '-c','user.name=Fixture','-c','user.email=build@example.invalid',
    '-c','commit.gpgSign=false','-c','core.fsmonitor=false',...args],{
    cwd:root,windowsHide:true,encoding:'utf8',stdio:['ignore','pipe','pipe'],
    env:Object.fromEntries(Object.entries(process.env).filter(([key])=>!/^GIT_/i.test(key)))
  }).trim();
  const {version} = manifest;
  assert.deepEqual(buildInfo(root),{version,channel:'development',source:'unknown',commit:''});
  assert.throws(()=>buildInfo(root,'preview'));
  assert.throws(()=>buildInfo(root,'../custom'));
  git('init','--quiet');
  git('add','.');
  git('commit','-qm','Synthetic base');
  const first = git('rev-parse','HEAD');
  assert.deepEqual(buildInfo(root,'preview'),{version,channel:'preview',source:'git',commit:first});
  // No resource file changed. A subsequent invocation must still see a new HEAD.
  git('commit','-qm','New revision','--allow-empty');
  const commit = git('rev-parse','HEAD');
  assert.notEqual(first,commit);
  assert.deepEqual(buildInfo(root),{version,channel:'development',source:'git',commit});
  const archive = join(work,'source.tar');
  git('archive','--format=tar','--output='+archive,'HEAD');
  // Unpack into another checkout. Its enclosing .git must never provide the SHA.
  const unpacked = join(root,'nested');
  mkdirSync(unpacked);
  execFileSync('tar',['-xf',archive,'-C',unpacked],{windowsHide:true});
  assert.deepEqual(buildInfo(unpacked,'custom'),{version,channel:'custom',source:'archive',commit});
  assert.throws(()=>buildInfo(unpacked,'preview'));
  writeFileSync(join(unpacked,'scripts/archive-commit.txt'),commit+' /private-label');
  assert.deepEqual(buildInfo(unpacked),{version,channel:'development',source:'unknown',commit:''});
  assert.deepEqual(buildInfo(root,'custom'),{version,channel:'custom',source:'modified',commit});
  assert.throws(()=>buildInfo(root,'preview'));
  rmSync(unpacked,{recursive:true});
  writeFileSync(join(root,'scripts/archive-commit.txt'),first);
  git('add','scripts/archive-commit.txt');
  assert.equal(buildInfo(root).source,'modified');
  assert.equal(buildInfo(root).commit,commit);
});

test('Desktop metadata is generated from the source root even with a different working directory',t=>{
  const cwd = temporary(t);
  const run = channel=>execFileSync(process.execPath,[fileURLToPath(new URL('../scripts/desktop-assets.mjs',import.meta.url))],{
    cwd,env:{...process.env,FW_BUILD_CHANNEL:channel},windowsHide:true,stdio:'pipe'
  });
  const read = file=>readFileSync(join(cwd,'resources',file),'utf8');
  const {version} = manifest;
  const numeric = version.split('-')[0].replaceAll('.',',')+',0';
  run('custom');
  const body = read('101.bin');
  const rc = read('bundle.rc');
  const qrc = read('bundle.qrc');
  assert.ok(body.includes(`name="fw-build" content="${version}" data-channel="custom"`));
  assert.ok(rc.includes('FILEVERSION '+numeric) && rc.includes('PRODUCTVERSION '+numeric));
  assert.ok(rc.includes(`VALUE "ProductVersion", "${version}"`));
  assert.ok(rc.includes('VALUE "Comments", "custom '));
  run('development');
  assert.ok(!read('101.bin').includes('data-channel="custom"'));
  assert.notEqual(read('bundle.qrc'),qrc);
  assert.notEqual(read('bundle.rc'),rc);
  assert.throws(()=>run('invalid'));
});
