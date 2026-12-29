// SPDX-License-Identifier: AGPL-3.0-only
// Review only files that can ship. Never log matching text or the value of a credential.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { posix } from 'node:path';
import { versionOf } from './build-info.mjs';
import { credentialPatterns } from './credentials.mjs';

const staged = process.argv.includes('--staged');
const git = (...args) => execFileSync('git', ['-c','core.fsmonitor=false',...args], {
  windowsHide:true, maxBuffer:16*1024*1024
});
const files = git('ls-files','-z','--cached',...(staged ? [] : ['--others','--exclude-standard']))
  .toString('utf8').split('\0').filter(Boolean);
const failures = [];
const documents = new Map();
const manifests = new Map();
const must = (condition, file, reason) => { if (!condition) failures.push(file + ' — ' + reason); };
const licenses = {
  LICENSE: '8d56b405468aad11f87ab5763f901e276e08d9646ff5c8481b1762b6b789e9ed',
  'LICENSES/GPL-3.0-only.txt': 'e57f1c320b8cf8798a7d2ff83a6f9e06a33a03585f6e065fea97f1d86db84052',
  'LICENSES/WebView2.txt': '0af8f1b807512aae39c2ac1aa4d0cae65cabecb6fd554b8439a5162a0d6eca55'
};

const patterns = [
  ['local user path', /[a-z]:[\\/]Users[\\/][\w.-]+|\/(?:home|Users)\/[\w.-]+\//i],
  ['local network address', /\b(?:192\.168|10\.\d{1,3}|172\.(?:1[6-9]|2[0-9]|3[01]))\.\d{1,3}\.\d{1,3}\b/],
  ...credentialPatterns
];

function reviewPng(file, buffer) {
  must(buffer.subarray(0,8).toString('hex') === '89504e470d0a1a0a',file,'not PNG');
  let pos = 8;
  while (pos + 12 <= buffer.length) {
    const tag = buffer.toString('ascii',pos+4,pos+8);
    must(!['tEXt','zTXt','iTXt','eXIf'].includes(tag),file,'unexpected image metadata');
    pos += 12 + buffer.readUInt32BE(pos);
  }
  must(pos === buffer.length,file,'unexpected image trailer');
}

for (const file of files) {
  const blocked = /(^|\/)(?:\.private|\.env[^/]*|\.npmrc|node_modules|dist|build|captures|recordings|local-sessions|mcp-session\.json|vacapi)(?:\/|$)|\.(?:xml|wav|flac|mp3|ogg|opus|m4a|har|pcap|pem|pfx|key|exe|dll|sys|zip|7z|log|sqlite|hydradash|local)$/i;
  if (blocked.test(file)) {
    failures.push('Forbidden publication path — ' + file);
    continue;
  }
  const raw = staged ? git('show',':' + file) : readFileSync(file);
  if (file.endsWith('.png')) { reviewPng(file,raw); continue; }
  must(!raw.includes(0),file,'unreviewed binary');
  const content = raw.toString('utf8').replaceAll('\r\n','\n');
  if (file==='package.json' || file==='package-lock.json') manifests.set(file,JSON.parse(content));
  if (file.endsWith('.md')) documents.set(file, content);
  if (Object.hasOwn(licenses,file)) {
    must(createHash('sha256').update(content).digest('hex') === licenses[file],file,'license text changed');
    continue;
  }
  for (const [reason, pattern] of patterns) must(!pattern.test(content),file,reason);
  if (/^(?:apps\/(?:native|windows|linux|macos)|tests\/(?:desktop|linux|macos))\/.*\.(?:cpp|hpp|mm)$/.test(file)) {
    must(content.startsWith('// SPDX-License-Identifier: AGPL-3.0-only\n'),file,'missing native SPDX identifier');
  }
  if (file.endsWith('.mjs')) {
    const spdx = file.startsWith('third_party/audiorouter/') ? 'GPL-3.0-only' : 'AGPL-3.0-only';
    must(content.startsWith('// SPDX-License-Identifier: ' + spdx + '\n'),file,'wrong SPDX identifier');
    if (!staged) execFileSync(process.execPath,['--check',file],{windowsHide:true});
  }
}
versionOf(manifests.get('package.json'), manifests.get('package-lock.json'));
for (const file of ['package.json','package-lock.json',...Object.keys(licenses),'README.md','README.zh-CN.md','THIRD_PARTY_NOTICES.md','third_party/upstreams.json']) {
  must(files.includes(file),file,'required attribution file missing');
}

// A checkout on Windows can mask broken case-sensitive image and document links.
// Check the actual tracked spelling, including when reviewing only the Git index.
for (const [file, source] of documents) {
  for (const match of source.matchAll(/\]\(([^)\s]+)\)|<(?:img|a)\s+(?:src|href)="([^"]+)"/g)) {
    const link = match[1] || match[2];
    if (link.startsWith('https://')) continue;
    const [path, anchor] = link.split('#');
    const target = path ? posix.join(posix.dirname(file), path) : file;
    const found = target.endsWith('/') ? files.some(p => p.startsWith(target)) : files.includes(target);
    must(found,file,'missing relative link ' + target);
    if (anchor && documents.has(target)) {
      const headings = [...documents.get(target).matchAll(/^#{1,6} (.+)$/gm)];
      const anchors = headings.map(m => m[1].toLowerCase().replace(/[^\p{L}\p{N} _-]/gu,'').replaceAll(' ','-'));
      must(anchors.includes(anchor),file,'missing section in ' + target);
    }
  }
}

if (failures.length) {
  console.error(failures.join('\n'));
  process.exitCode = 1;
} else {
  console.log(`Checked ${files.length} ${staged ? 'index' : 'source'} files, local links, license text, metadata and common private-data patterns.`);
}
