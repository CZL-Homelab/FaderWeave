// SPDX-License-Identifier: AGPL-3.0-only
// Separate, opt-in companion. The observer service is never exposed here.
import { randomBytes, randomInt, timingSafeEqual, X509Certificate } from 'node:crypto';
import { createServer as httpServer } from 'node:http';
import { createServer as httpsServer } from 'node:https';
import { isIPv4 } from 'node:net';
import { createSecureContext } from 'node:tls';
import { readFileSync } from 'node:fs';

const loop = '127.0.0.1';
export const privateV4 = addr => isIPv4(addr) && /^(?:10\.|172\.(?:1[6-9]|2\d|3[01])\.|192\.168\.)/.test(addr);
const secret = bytes=>randomBytes(bytes).toString('base64url');
const equal = (a,b)=>typeof a==='string' && typeof b==='string' && Buffer.byteLength(a)===Buffer.byteLength(b)
  && timingSafeEqual(Buffer.from(a),Buffer.from(b));
const number = n=>Number.isSafeInteger(n) && n>0;
const fields = (data,keys)=>data && typeof data==='object' && !Array.isArray(data)
  && Object.keys(data).length===keys.length && keys.every(k=>Object.hasOwn(data,k));
const namePattern = /^[^\u0000-\u001f\u007f-\u009f\u061c\u200e\u200f\u202a-\u202e\u2066-\u2069]{1,32}$/u;
const endpoint = /^\/api\/v1\/(pair|events|control|leave)$/;
const limits = {invite:90_000,confirm:60_000,session:4*60*60_000,reconnect:12_000,edit:1800,studio:7000};
const headers = {
  'Content-Security-Policy':"default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'",
  'Cache-Control':'no-store','Referrer-Policy':'no-referrer','X-Content-Type-Options':'nosniff',
  'Cross-Origin-Resource-Policy':'same-origin','X-Frame-Options':'DENY',
  'Permissions-Policy':'camera=(), microphone=(), geolocation=(), display-capture=()'
};
const reply = (res,status,data={})=>{
  if (res.destroyed || res.writableEnded) return;
  res.writeHead(status,{'Content-Type':'application/json; charset=utf-8'});
  res.end(JSON.stringify(data));
};

function assets() {
  return new Map([
    ['/','remote/index.html','text/html'],['/phone.css','remote/phone.css','text/css'],
    ['/theme.js','console/theme.js','text/javascript'],['/themes.css','console/themes.css','text/css'],
    ['/phone.mjs','remote/phone.mjs','text/javascript'],['/mark.svg','console/mark.svg','image/svg+xml']
  ].map(([route,file,type])=>[route,{type,body:readFileSync(new URL('../apps/'+file,import.meta.url))}]));
}

export function remoteAddress({bind,host=bind,port,cert,key}) {
  if (bind!==loop && !privateV4(bind)) throw Error('Choose a private IPv4 interface');
  if (!Number.isInteger(port) || port<1024 || port>65535) throw Error('Invalid port');
  if (!(isIPv4(host) ? host===bind : typeof host==='string' && host.length<=160 && host.includes('.') &&
      host.split('.').every(s=>/^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/i.test(s))))
    throw Error('Invalid certificate hostname');
  if (!cert || !key) {
    if (bind!==loop || host!==loop || cert || key) throw Error('LAN requires a certificate and private key');
    return 'http://'+loop+':'+port;
  }
  const leaf=new X509Certificate(cert);
  createSecureContext({cert,key,minVersion:'TLSv1.2'});
  if (Date.parse(leaf.validFrom)>Date.now() || Date.parse(leaf.validTo)<=Date.now() ||
      !(isIPv4(host) ? leaf.checkIP(host) : leaf.checkHost(host,{subject:'never'})))
    throw Error('Certificate does not cover this host or has expired');
  return 'https://'+host.toLowerCase()+':'+port;
}

// Construct an explicit allowlist even if a future Studio adds fields.
function snapshot(data,run) {
  if (data.run!==run || !number(data.revision) || !['mix','probe'].includes(data.mode) ||
      !Array.isArray(data.rows) || !data.rows.length || data.rows.length>16) return;
  const rows=[], ids=new Set();
  for (const item of data.rows) {
    if (!item || typeof item.input!=='boolean' || typeof item.id!=='string' ||
        !(item.input ? /^in[1-8]$/ : /^bus\.[AB][1-8]$/).test(item.id) || ids.has(item.id) ||
        !Number.isFinite(item.gain) || item.gain < -60 || item.gain>12 || typeof item.mute!=='boolean' ||
        typeof item.label!=='string' || item.label.length>80 || !Number.isInteger(item.total) ||
        !Number.isInteger(item.open) || item.open<0 || item.open>item.total || item.total>8) return;
    const {id,input,label,gain,mute,open,total}=item;
    const tag=input?'IN '+id.slice(2).padStart(2,'0'):id.slice(4);
    const role=typeof item.role==='string' && /^[a-zA-Z]{1,24}$/.test(item.role) ? item.role : 'input';
    rows.push({id,input,tag,label,role,gain,mute,open,total});
    ids.add(id);
  }
  return {type:'view',run,revision:data.revision,mode:data.mode,rows};
}

async function body(req) {
  let size=0;
  const parts=[];
  for await (const part of req) {
    size+=part.length;
    if (size>1024) throw Error('Large packet');
    parts.push(part);
  }
  return JSON.parse(Buffer.concat(parts).toString());
}

export function createCompanion(config, output, now=Date.now) {
  const origin=remoteAddress(config), authority=new URL(origin).host;
  const content=assets(), devices=new Map(), budgets=new Map();
  let epoch, lastFrame=0;
  const notify=data=>output({...data,epoch});
  const expired=c=>now()>=c.expires || (!c.stream && now()>=c.reconnect);
  const stale=()=>now()>=deadline || (now()-lastFrame>=limits.studio && [...devices.values()].some(c=>c.grants));
  let server, run, invitation, timer, view, lastPing=0, deadline=0;
  const send = (client,event,encoded)=>{
    const res=client.stream;
    if (!res || res.destroyed) return;
    if (res.writableNeedDrain) {
      if (event.type!=='meters') res.destroy();
      return;
    }
    res.write(encoded??JSON.stringify(event)+'\n');
  };
  const report = c=>{
    if (c.grants && view) send(c,{...view,rows:view.rows.map(row=>({...row,writable:c.grants.has(row.id)}))});
    else send(c,{type:'pending'});
  };
  function finish(client,status) {
    if (!client.edit) return;
    const {res,seq,timeout}=client.edit;
    clearTimeout(timeout);
    client.edit=null;
    if (status===409) report(client);
    reply(res,status,{seq,ok:status===200});
  }
  function forget(client) {
    devices.delete(client.device);
    finish(client,401);
    send(client,{type:'closed'});
    client.stream?.end();
    client.token='';
    notify({type:'removed',device:client.device});
  }
  function stop() {
    if (!server) return;
    clearInterval(timer);
    const old=server;
    server=invitation=view=run=null;
    for (const c of devices.values()) forget(c);
    budgets.clear();
    old.close();
    const kill=setTimeout(()=>old.closeAllConnections(),200);
    kill.unref();
    notify({type:'stopped'});
  }
  function invite() {
    if (!server?.listening || devices.size>=4 || [...devices.values()].some(c=>!c.grants)) return;
    invitation={token:secret(24),expires:now()+limits.invite};
    notify({type:'invitation',url:origin+'/#'+invitation.token,expires:invitation.expires});
  }
  function tick() {
    const time=now();
    if (stale()) return stop();
    if (invitation && time>=invitation.expires) {
      invitation=null;
      notify({type:'expired'});
    }
    for (const c of devices.values()) {
      if (expired(c)) forget(c);
      else if (time-lastPing>=3000) send(c,{type:'ping'});
    }
    if (time-lastPing>=3000) lastPing=time;
    if (!invitation && !devices.size && server?.listening) stop();
  }
  function allowed(key,limit,ms) {
    const time=now();
    let entry=budgets.get(key);
    if (!entry || entry.until<=time) {
      if (!entry && budgets.size>=256) {
        for (const [id,item] of budgets) if (item.until<=time) budgets.delete(id);
        if (budgets.size>=256) return false;
      }
      budgets.set(key,entry={count:0,until:time+ms});
    }
    return ++entry.count<=limit;
  }
  async function route(instance,req,res) {
    for (const [key,value] of Object.entries(headers)) res.setHeader(key,value);
    const ip=req.socket.remoteAddress;
    if (server!==instance || stale() || (ip!==loop && !privateV4(ip)) ||
        req.headers.host!==authority || (req.headers.origin!==undefined && req.headers.origin!==origin) ||
        (req.headers['sec-fetch-site'] && !['same-origin','none'].includes(req.headers['sec-fetch-site'])))
      return reply(res,403);
    if (!allowed(ip,100,10_000)) return reply(res,429);
    if (req.method==='GET' && content.has(req.url)) {
      const file=content.get(req.url);
      res.writeHead(200,{'Content-Type':file.type+'; charset=utf-8'});
      return res.end(file.body);
    }
    const action=endpoint.exec(req.url)?.[1];
    if (!action || req.method!==(action==='events'?'GET':'POST')) return reply(res,404);
    if (action!=='events' && (!/^application\/json(?:;\s*charset=utf-8)?$/i.test(req.headers['content-type']||'') ||
        req.headers['transfer-encoding'] || !(+req.headers['content-length']<=1024))) return reply(res,415);
    if (action==='pair') {
      if (!allowed('pair:'+ip,8,60_000) || !allowed('attempts',40,60_000)) return reply(res,429);
      const data=await body(req);
      if (!fields(data,['invite','name']) || typeof data.name!=='string' || !namePattern.test(data.name) ||
          data.name.length>32 || !data.name.trim()) return reply(res,400);
      if (server!==instance || stale() || !invitation || now()>=invitation.expires || !equal(data.invite,invitation.token)) return reply(res,403);
      invitation=null;
      const device=secret(12),token=secret(32),code=String(randomInt(1_000_000)).padStart(6,'0');
      const expires=now()+limits.confirm;
      devices.set(device,{device,token,expires,reconnect:now()+limits.reconnect,seq:0});
      notify({type:'pending',name:data.name.trim(),code,device,expires});
      return reply(res,201,{token,code});
    }
    const token=/^Bearer ([A-Za-z0-9_-]{43})$/.exec(req.headers.authorization)?.[1];
    const c=Array.from(devices.values()).find(client=>equal(client.token,token));
    if (!c || expired(c)) return reply(res,401);
    if (action==='events') {
      if (c.stream) c.stream.end();
      res.writeHead(200,{'Content-Type':'application/x-ndjson; charset=utf-8','X-Accel-Buffering':'no'});
      c.stream=res;
      res.on('close',()=>{
        if (c.stream===res) { c.stream=null; c.reconnect=now()+limits.reconnect; }
      });
      return report(c);
    }
    const input=await body(req);
    if (server!==instance || devices.get(c.device)!==c || expired(c) || stale()) return reply(res,401);
    if (action==='leave') {
      if (!fields(input,[])) return reply(res,400);
      forget(c); return reply(res,200,{ok:true});
    }
    if (!fields(input,['seq','revision','run','id','field','value']) || !number(input.seq) || !number(input.revision) ||
        !number(input.run) || typeof input.id!=='string') return reply(res,400);
    const {seq,revision,id,field,value}=input;
    if (!c.grants?.has(id)) return reply(res,403);
    const row=view?.rows.find(row=>row.id===id);
    if (!c.stream || !row || input.run!==run || revision!==view.revision || seq<=c.seq || c.edit) {
      report(c);
      return reply(res,409,{ok:false,seq});
    }
    const mute=field==='mute' && typeof value==='boolean' && value!==row.mute;
    const gain=field==='gain' && Number.isFinite(value) && value!==row.gain &&
      (value===Math.max(-60,row.gain-1) || value===Math.min(12,row.gain+1));
    const gainSet=field==='gain-set' && Number.isFinite(value) && value>=-60 && value<=12 && value!==row.gain;
    if (!mute && !gain && !gainSet) return reply(res,400);
    c.seq=seq;
    c.edit={seq,res,timeout:setTimeout(()=>finish(c,409),limits.edit)};
    notify({type:'edit',device:c.device,seq,run,revision,id,field,value,time:now()});
  }
  function start(id,generation) {
    if (server || !number(id) || !number(generation)) return;
    epoch=generation;
    run=id;
    deadline=now()+limits.session;
    const handler=(req,res)=>route(instance,req,res).catch(()=>reply(res,400));
    const options={maxHeaderSize:8192,headersTimeout:5000,requestTimeout:8000,connectionsCheckingInterval:1000};
    const instance=config.cert ? httpsServer({...options,cert:config.cert,key:config.key,
      minVersion:'TLSv1.2',handshakeTimeout:5000},handler) : httpServer(options,handler);
    server=instance;
    instance.maxConnections=32;
    instance.on('error',()=>{ if (server===instance) { stop(); notify({type:'unavailable'}); } });
    instance.on('clientError',(_error,socket)=>socket.destroy());
    instance.listen({host:config.bind,port:config.port,exclusive:true},()=>{
      if (server!==instance) { instance.close(); return; }
      invite();
      timer=setInterval(tick,1000);
      timer.unref();
    });
  }
  function handle(m) {
    if (!m || typeof m.type!=='string') return;
    if (m.type==='ready') return output({type:'configured',origin});
    if (m.type==='start') return start(m.run,m.epoch);
    if (!server || m.epoch!==epoch) return;
    if (stale()) return stop();
    if (m.type==='stop') return stop();
    if (m.type==='invite') return invite();
    if (m.type==='cancel') { invitation=null; return tick(); }
    const client=devices.get(m.device);
    if (m.type==='revoke' && client) return forget(client);
    if (m.type==='approve' && client && !client.grants && !expired(client) &&
        m.run===run && Array.isArray(m.ids) && m.ids.length<=16 && view &&
        m.ids.every(id=>view.rows.some(row=>row.id===id))) {
      if (![...devices.values()].some(c=>c.grants)) lastFrame=now();
      client.grants=new Set(m.ids);
      client.expires=deadline;
      report(client);
    }
    if (m.type==='view') {
      const next=snapshot(m,run);
      if (!next || (view && next.revision<view.revision)) return stop();
      lastFrame=now();
      view=next;
      for (const c of devices.values()) if (c.grants) report(c);
    }
    if (m.type==='meters' && view && m.revision===view.revision && Array.isArray(m.peaks) &&
        m.peaks.length===view.rows.length && m.peaks.every(x=>x===null || Number.isFinite(x))) {
      lastFrame=now();
      const event={type:'meters',revision:view.revision,peaks:m.peaks};
      const frame=JSON.stringify(event)+'\n';
      for (const c of devices.values()) if (c.grants) send(c,event,frame);
    }
    if (m.type==='ack' && client?.edit && !expired(client) && client.edit.seq===m.seq) finish(client,m.ok===true?200:409);
  }
  return {handle,stop,origin,tick};
}
