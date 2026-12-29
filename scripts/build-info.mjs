// SPDX-License-Identifier: AGPL-3.0-only
// Build time only. The resource generator embeds just these bounded fields.
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

export function versionOf(manifest, lock) {
  const { version } = manifest;
  const match = typeof version === 'string' &&
    /^(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})(?:-dev)?$/.exec(version);
  if (!match || match.slice(1).some(n=>Number(n)>65535)) throw Error('Invalid desktop package version');
  if (lock && (version!==lock.version || version!==lock.packages?.['']?.version))
    throw Error('Root versions in package.json and package-lock.json must match');
  return version;
}

const fullId = value => /^(?:[0-9a-f]{40}|[0-9a-f]{64})$/.test(value) && !/^0+$/.test(value);

function provenance(root) {
  const unknown = { source:'unknown', commit:'' };
  try {
    // Never climb into an enclosing checkout or accept a CI environment SHA.
    if (!existsSync(join(root,'.git'))) {
      const commit = readFileSync(join(root,'scripts/archive-commit.txt'),'utf8').trim();
      return fullId(commit) ? { source:'archive', commit } : unknown;
    }
    const env = Object.fromEntries(Object.entries(process.env).filter(([key])=>!/^GIT_/i.test(key)));
    const git = (...args)=>execFileSync('git',[
      '--no-optional-locks','-c','core.fsmonitor=false',...args
    ],{ cwd:root, env, windowsHide:true, timeout:5000, encoding:'utf8', stdio:['ignore','pipe','ignore'] }).trim();
    const head = ()=>git('rev-parse','--verify','HEAD^{commit}');
    const commit = head();
    if (!fullId(commit) || git('rev-parse','--show-prefix')) return unknown;
    const changes = git('status','--porcelain','--untracked-files=normal');
    if (head()!==commit) throw Error();
    return { source:changes ? 'modified' : 'git', commit };
  } catch {
    return unknown;
  }
}

export function buildInfo(root, channel='development') {
  if (!['development','preview','custom'].includes(channel)) throw Error('Invalid build channel');
  const version = versionOf(JSON.parse(readFileSync(join(root,'package.json'),'utf8')));
  const { source, commit } = provenance(root);
  if (channel==='preview' && source!=='git') throw Error('Preview builds require a clean Git checkout');
  return { version, channel, source, commit };
}
