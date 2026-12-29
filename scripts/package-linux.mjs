// SPDX-License-Identifier: AGPL-3.0-only
// Build unsigned Linux packages from one reviewed commit. Each runs its hidden
// self-test in clean containers of the systems it should support.
import { versionOf } from './build-info.mjs';
import { execFileSync, spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const cwd = fileURLToPath(new URL('../', import.meta.url));
const debian = 'apt-get update -q && apt-get install -yq --no-install-recommends';
// What a desktop system already has. The AppImage takes these from the host.
const desktop = {
  apt:'libpipewire-0.3-0t64 libegl1 libgl1 libfontconfig1 libxkbcommon0 libasound2t64 libcom-err2 libgpg-error0 fonts-dejavu-core',
  dnf:'pipewire-libs mesa-libEGL mesa-libGL fontconfig libxkbcommon alsa-lib libcom_err libgpg-error dejavu-sans-fonts'
};
const packages = {
  deb:{file:/\.deb$/,systems:{
    'docker.io/library/debian:13':debian + ' /package/*.deb',
    'docker.io/library/ubuntu:26.04':debian + ' /package/*.deb'}},
  rpm:{file:/\.rpm$/,systems:{
    'registry.fedoraproject.org/fedora:44':'dnf install -yq --setopt=install_weak_deps=False util-linux /package/*.rpm',
    'registry.fedoraproject.org/fedora:45':'dnf install -yq --setopt=install_weak_deps=False util-linux /package/*.rpm'}},
  appimage:{file:/\.AppImage$/,systems:{
    'docker.io/library/ubuntu:24.04':debian + ' ' + desktop.apt,
    'docker.io/library/debian:13':debian + ' ' + desktop.apt,
    'registry.fedoraproject.org/fedora:45':'dnf install -yq --setopt=install_weak_deps=False util-linux ' + desktop.dnf}}
};
const kinds = process.argv.length > 2 ? process.argv.slice(2) : Object.keys(packages);
if (!kinds.every(kind=>Object.hasOwn(packages,kind))) throw Error('Usage: package-linux.mjs [deb] [rpm] [appimage]');

const run = (command,args) => execFileSync(command,args,{cwd,maxBuffer:64*1024*1024}).toString().trimEnd();
const git = (...args) => run('git',['-c','core.fsmonitor=false',...args]);
if (git('status','--porcelain','--untracked-files=normal')) throw Error('Commit the reviewed changes first. Packaging reads HEAD.');
const revision = git('rev-parse','HEAD');
if (git('ls-tree','-r',revision).split('\n').some(entry=>!/^100(644|755) blob /.test(entry))) {
  throw Error('Review symlinks or submodules before packaging.');
}
console.log(run(process.execPath,['scripts/check.mjs','--staged']));
const version = versionOf(JSON.parse(git('show',revision + ':package.json')));
const label = version + '-' + revision.slice(0,8);
const out = join(cwd,'dist','linux',label);
mkdirSync(join(cwd,'dist','linux'),{recursive:true});
mkdirSync(out); // Never replace an earlier build.

const temporary = mkdtempSync(join(tmpdir(),'fw-package-'));
const container = (log,args) => new Promise((resolve,reject)=>{
  const child = spawn('podman',args,{cwd,stdio:['ignore','pipe','pipe']});
  let text = '';
  for (const stream of [child.stdout,child.stderr]) stream.on('data',data=>{ text = (text + data).slice(-200000); });
  child.on('error',reject);
  child.on('close',code=>code ? reject(Error(log + ' failed\n' + text.slice(-3000))) : resolve(text));
});
async function build(kind) {
  const {file,systems} = packages[kind];
  const image = 'localhost/faderweave-build-' + kind;
  const folder = join(temporary,kind);
  mkdirSync(folder);
  await container(kind + ' environment',['build','-q','--target',kind,'-t',image,'-f','apps/linux/package/Containerfile',join(temporary,'empty')]);
  await container(kind + ' build',['run','--rm','--network=none','-e','FW_VERSION=' + label,
    '-v',join(temporary,'source') + ':/src:ro,z','-v',folder + ':/out:Z',image,'/src/apps/linux/package/build.sh',kind]);
  const found = readdirSync(folder);
  if (found.length !== 1 || !file.test(found[0])) throw Error('Unexpected files for ' + kind);
  // An ordinary user starts the app. Chromium keeps its own sandbox.
  const user = 'setpriv --reuid tester --regid tester --init-groups env HOME=/home/tester ';
  const start = kind === 'appimage' ? 'cp /package/*.AppImage /tmp/app && chmod 755 /tmp/app && ' +
    user + 'APPIMAGE_EXTRACT_AND_RUN=1 /tmp/app --self-test' : user + 'faderweave --self-test';
  await Promise.all(Object.entries(systems).map(async ([system,install])=>{
    // Chromium draws through shared memory. The default of 64 MB is barely enough and fails under load.
    const report = await container(kind + ' on ' + system,['run','--rm','--shm-size=1g','--security-opt','seccomp=unconfined','--security-opt','label=disable',
      '-v',folder + ':/package:ro',system,'sh','-c',`(${install}) >/tmp/log 2>&1 || { tail -40 /tmp/log; exit 1; }
useradd -m tester && ${start}`]);
    if (!report.includes('Self-test passed')) throw Error(kind + ' on ' + system + '\n' + report);
    console.log(kind + ' passed on ' + system);
  }));
  const name = found[0];
  copyFileSync(join(folder,name),join(out,name)); // Keeps the AppImage executable.
  return name;
}
try {
  for (const name of ['empty','source']) mkdirSync(join(temporary,name));
  const source = 'FaderWeave-' + label + '-source.tar.gz';
  git('archive','--format=tar.gz','--prefix=FaderWeave/','--output=' + join(out,source),revision);
  run('tar',['-xzf',join(out,source),'--strip-components=1','-C',join(temporary,'source')]);
  const results = await Promise.allSettled(kinds.map(build));
  const failed = results.filter(result=>result.status === 'rejected');
  if (failed.length) throw Error(failed.map(result=>result.reason.message).join('\n'));
  const names = [source,...results.map(result=>result.value)];
  const sums = names.map(name=>createHash('sha256').update(readFileSync(join(out,name))).digest('hex') + '  ' + name).join('\n') + '\n';
  writeFileSync(join(out,'SHA256SUMS.txt'),sums);
  console.log('Built from ' + revision + ' in ' + out + '\n' + sums);
} catch (error) {
  rmSync(out,{recursive:true,force:true});
  throw error;
} finally { rmSync(temporary,{recursive:true,force:true}); }
