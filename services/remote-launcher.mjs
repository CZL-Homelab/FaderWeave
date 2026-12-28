// SPDX-License-Identifier: AGPL-3.0-only
import { spawn } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { networkInterfaces } from 'node:os';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { fileURLToPath } from 'node:url';
import { createCompanion, privateV4 } from './remote.mjs';

export class SetupCancelled extends Error {}

// Read answers directly in Node. Never re-evaluate a pasted path as a shell command.
export async function setup(ask,interfaces=networkInterfaces()) {
  const mode=(await ask('Enter = 本机演练 / Local only     2 = 局域网 HTTPS / LAN     Q = 退出 / Exit\n> ')).trim();
  if (!mode || mode==='1') return ['--local'];
  if (mode!=='2') throw new SetupCancelled();
  const ips=[...new Set(Object.values(interfaces).flat().filter(item=>
    item && !item.internal && privateV4(item.address)).map(item=>item.address))];
  if (!ips.length) throw Error('No private IPv4 adapter');
  const prompt=ips.map((ip,i)=>'  '+(i+1)+'   '+ip).join('\n');
  const index=Number(await ask(prompt+'\n选择可信网卡编号 / Select adapter number > '));
  if (!Number.isInteger(index) || !ips[index-1]) throw new SetupCancelled();
  const bind=ips[index-1];
  const host=(await ask('证书中的主机名，回车使用上述 IP / DNS name, Enter for IP > ')).trim() || bind;
  const path=async text=>(await ask(text)).trim().replace(/^"([^"]+)"$/,'$1');
  const cert=await path('手机信任的证书链文件 / Trusted certificate chain (.pem) > ');
  const key=await path('对应的私钥文件路径，勿粘贴密钥内容 / Key file path (.pem) > ');
  if (!cert || !key) throw new SetupCancelled();
  return ['--bind',bind,'--host',host,'--cert',cert,'--key',key];
}

// Only arguments supplied at the local launcher can select the TLS files.
// No IPC message or network request can supply a path or a bind address.
export function configuration(args) {
  const {values:v}=parseArgs({args,options:{
    local:{type:'boolean'},port:{type:'string'},bind:{type:'string'},host:{type:'string'},
    cert:{type:'string'},key:{type:'string'}
  }});
  const port=Number(v.port??'8765');
  if (v.local && !v.bind && !v.host && !v.cert && !v.key) return {bind:'127.0.0.1',port};
  if (v.local || !v.bind || !v.cert || !v.key || !Object.values(networkInterfaces()).flat()
    .some(entry=>entry.family==='IPv4' && !entry.internal && entry.address===v.bind)) throw Error('Invalid interface');
  return {port,bind:v.bind,host:v.host??v.bind,cert:readFileSync(v.cert),key:readFileSync(v.key)};
}

export function launch(config,{isolated=false,observe=()=>{}}={}) {
  if (isolated && config.bind!=='127.0.0.1') throw Error('Tests are loopback only');
  const root=fileURLToPath(new URL('../',import.meta.url));
  const packaged=join(root,'FaderWeave.exe');
  const exe=existsSync(packaged)?packaged:resolve(root,'.private/windows-x64/Release/FaderWeave.exe');
  if (!existsSync(exe)) throw Error('Build Studio first');
  let ended=false,child;
  const service=createCompanion(config,data=>{
    if (ended) return;
    if (!child.stdin.writable || child.stdin.writableLength>65536) { disconnect(); return; }
    child.stdin.write(JSON.stringify(data)+'\n');
    if (isolated) observe('in',data);
  });
  child=spawn(exe,[isolated?'--self-test-remote-stdio':'--remote-stdio'],{
    cwd:root,stdio:['pipe','pipe','ignore'],windowsHide:isolated
  });
  function disconnect() {
    if (ended) return;
    ended=true;
    service.stop();
    child.stdin.destroy();
    child.stdout.destroy();
  }
  let pending='';
  child.stdout.setEncoding('utf8');
  child.stdout.on('data',chunk=>{
    pending+=chunk;
    while (!ended) {
      const end=pending.indexOf('\n');
      if (end<0) break;
      const line=pending.slice(0,end);
      if (Buffer.byteLength(line)>32768) return disconnect();
      pending=pending.slice(end+1);
      try {
        const data=JSON.parse(line);
        if (isolated) observe('out',data);
        service.handle(data);
      } catch { disconnect(); return; }
    }
    if (Buffer.byteLength(pending)>32768) disconnect();
  });
  child.stdout.on('end',disconnect);
  child.stdout.on('error',disconnect);
  child.stdin.on('error',disconnect);
  const done=new Promise(resolve=>{
    child.once('error',()=>{disconnect();resolve(1);});
    child.once('exit',code=>{disconnect();resolve(code??1);});
  });
  return {done,disconnect};
}
