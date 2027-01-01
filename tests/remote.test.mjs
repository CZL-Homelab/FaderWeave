// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { createServer } from 'node:net';
import { get } from 'node:http';
import { createCompanion, privateV4, remoteAddress } from '../services/remote.mjs';
import { setup, SetupCancelled, configuration } from '../services/remote-launcher.mjs';

const bind='127.0.0.1', local={bind,port:8765};
const run=54, epoch=1;
const source={id:'in2',input:true,label:'Voice',role:'mic',gain:-6,mute:false,open:1,total:1};
const output={...source,id:'bus.A1',input:false,label:'Mix',role:'headphones'};
const view={type:'view',mode:'probe',revision:3,rows:[{...source,endpoint:'private',pid:7331},output]};
const edit={id:'in2',seq:1,run,revision:3,field:'mute',value:true};

async function rig(t) {
  const reserve=createServer().listen(0,bind);
  await once(reserve,'listening');
  const {port}=reserve.address();
  await new Promise(resolve=>reserve.close(resolve));
  let time=500;
  const events=[], next=Promise.withResolvers();
  const server=createCompanion({bind,port},m=>{
    events.push(m);
    if (m.type==='invitation') next.resolve();
    if (m.type==='unavailable') next.reject(Error('Port unavailable'));
  },()=>time);
  t.after(server.stop);
  const handle=m=>server.handle({run,epoch,...m});
  handle({type:'ready'});
  assert.equal(events[0].type,'configured');
  handle({type:'start'});
  handle(view);
  await next.promise;
  const last=type=>events.findLast(e=>e.type===type);
  const invitation=()=>new URL(last('invitation').url).hash.slice(1);
  const request=(path,options={})=>fetch(server.origin+path,{signal:AbortSignal.timeout(5000),...options});
  const auth=token=>token?{authorization:'Bearer '+token}:{};
  const post=(endpoint,body,token,headers)=>request('/api/v1/'+endpoint,{method:'POST',
    headers:{'content-type':'application/json',...auth(token),...headers},body:JSON.stringify(body)});
  const pair=(name='Test',invite=invitation())=>post('pair',{invite,name});
  async function phone(ids) {
    const response=await pair();
    assert.equal(response.status,201);
    const {token,code}=await response.json();
    const {device,code:shown}=last('pending');
    assert.ok(code===shown && /^\d{6}$/.test(code));
    const stream=await request('/api/v1/events',{headers:auth(token)});
    assert.equal(stream.status,200);
    const reader=stream.body.pipeThrough(new TextDecoderStream()).getReader();
    let pending='';
    const read=async()=>{
      while (!pending.includes('\n')) {
        const {done,value}=await reader.read();
        if (done) throw Error('Missing event');
        pending+=value;
      }
      const split=pending.indexOf('\n'),data=JSON.parse(pending.slice(0,split));
      pending=pending.slice(split+1);
      return data;
    };
    assert.deepEqual(await read(),{type:'pending'});
    const approve=ids=>handle({type:'approve',device,ids});
    if (ids) approve(ids);
    return {token,device,read,approve,control:changes=>post('control',{...edit,...changes},token)};
  }
  return {server,handle,events,last,invitation,post,request,pair,phone,advance:n=>{time+=n;}};
}

test('only a named private adapter and matching TLS can leave loopback',async()=>{
  assert.deepEqual(configuration(['--local']),local);
  const sample=[172,23,1,2].join('.');
  assert.equal(privateV4(sample),true);
  for (const ip of ['0.0.0.0','::1','localhost',bind,'203.0.113.7',[172,32,1,1].join('.')]) {
    assert.equal(privateV4(ip),false);
  }
  for (const config of [{bind:sample},{bind:'0.0.0.0'},{port:80},{port:65536},{host:'example.invalid'},
      {host:'evil.invalid/foo'},{host:'a@b.invalid'},{cert:'bad',key:'bad'}]) {
    assert.throws(()=>remoteAddress({...local,...config}));
  }
  assert.deepEqual(await setup(async()=>'',{}),['--local']);
  await assert.rejects(setup(async()=>'q',{}),SetupCancelled);
  const answers=['2','1','','"a b.pem"','key.pem'];
  assert.deepEqual(await setup(async()=>answers.shift(),{virtual:[{address:bind,internal:true},{address:sample}]}),
    ['--bind',sample,'--host',sample,'--cert','a b.pem','--key','key.pem']);
});

test('closed asset set, no cross-origin access, no redirects or cached pairing state',async t=>{
  const {server,request,post,pair,invitation}=await rig(t);
  const root=await request('/');
  assert.equal(root.status,200);
  assert.match(root.headers.get('cache-control'),/no-store/);
  assert.match(root.headers.get('content-security-policy'),/frame-ancestors 'none'/);
  assert.ok(!(await root.text()).includes(invitation()));
  for (const path of ['/services/remote.mjs','/api/v1/events?token=bad','/api/v1/pair','/launch','/mcp','/LICENSE']) {
    assert.equal((await request(path)).status,404);
  }
  const host=await new Promise((resolve,reject)=>get(server.origin,{headers:{Host:'other.invalid'}},
    res=>{res.resume();resolve(res.statusCode);}).on('error',reject));
  assert.equal(host,403);
  assert.equal((await request('/',{headers:{origin:'https://other.invalid'}})).status,403);
  assert.equal((await request('/api/v1/events')).status,401);
  assert.equal((await post('pair',{},null,{'content-type':'text/plain'})).status,415);
  assert.equal((await post('pair',{name:'a'.repeat(1200)})).status,415);
  assert.equal((await pair('a\u200fb')).status,400);
  assert.equal((await pair('Tablet','invalid')).status,403);
  for(let i=0;i<6;i++) assert.equal((await pair('Tablet','invalid')).status,403);
  assert.equal((await pair()).status,429);
});

test('one invite, explicit grant, read-only peer, minimal payload and acknowledged changes',async t=>{
  const {server,handle,events,phone,pair,invitation,last,post}=await rig(t);
  const invite=invitation();
  const a=await phone();
  assert.equal((await pair('Copy',invite)).status,403);
  assert.equal((await a.control()).status,403);
  handle({type:'invite'});
  assert.equal(events.filter(m=>m.type==='invitation').length,1);
  a.approve(['in2']);
  const first=await a.read();
  assert.equal(first.rows[0].writable,true);
  assert.equal(first.rows[1].writable,false);
  assert.ok(!JSON.stringify(first).includes('private'));
  assert.ok(!('pid' in first.rows[0]));
  handle({type:'invite'});
  const b=await phone([]);
  assert.ok((await b.read()).rows.every(r=>!r.writable));
  assert.equal((await b.control()).status,403);
  assert.equal((await a.control({id:'bus.A1'})).status,403);
  for (const packet of [{field:'gain',value:12},{field:'macro'},{value:false},{other:0},{seq:0}]) {
    assert.equal((await a.control(packet)).status,400);
  }
  assert.equal(events.some(m=>m.type==='edit'),false);
  handle({type:'meters',revision:3,peaks:[-25,null]});
  assert.deepEqual((await a.read()).peaks,[-25,null]);
  const response=a.control();
  for (let i=0;i<200 && !last('edit');i++) await new Promise(resolve=>setTimeout(resolve,5));
  assert.ok(last('edit')?.device===a.device);
  assert.equal((await a.control({seq:2})).status,409);
  await a.read();
  handle({...view,revision:4,rows:[{...source,mute:true},output]});
  handle({type:'ack',device:a.device,seq:1,ok:true});
  assert.equal((await response).status,200);
  assert.equal((await a.read()).rows[0].mute,true);
  assert.equal((await b.read()).type,'meters');
  assert.equal((await b.read()).rows[0].mute,true);
  for (const payload of [{seq:2},{seq:1,revision:4,value:false},{seq:2,revision:4,run:5}]) {
    assert.equal((await a.control(payload)).status,409);
    assert.equal((await a.read()).revision,4);
  }
  assert.equal(events.filter(m=>m.type==='edit').length,1);
  handle({type:'revoke',device:a.device});
  assert.equal((await a.read()).type,'closed');
  assert.equal((await a.control()).status,401);
  assert.equal((await post('leave',{unexpected:true},b.token)).status,400);
  assert.equal((await post('leave',{},b.token)).status,200);
  server.tick();
  assert.equal(events.at(-1).type,'stopped');
});

test('gain-set passes through the real handler as an absolute edit, old gain stays +/-1',async t=>{
  const {handle,phone,events}=await rig(t);
  const a=await phone(['in2']);
  await a.read(); // approved view, in2 writable at gain -6
  // Out-of-range, no-op (current gain) and non-finite values never reach host.
  for (const packet of [{field:'gain-set',value:13},{field:'gain-set',value:-61},
      {field:'gain-set',value:-6},{field:'gain-set',value:'-7.5'}]) {
    assert.equal((await a.control(packet)).status,400,JSON.stringify(packet));
  }
  // The old relative protocol still rejects anything but a 1 dB step.
  assert.equal((await a.control({field:'gain',value:-7.5})).status,400);
  assert.equal(events.filter(m=>m.type==='edit').length,0);
  const response=a.control({field:'gain-set',value:-7.5});
  for (let i=0;i<200 && !events.some(m=>m.type==='edit');i++) await new Promise(resolve=>setTimeout(resolve,5));
  const editEvent=events.findLast(m=>m.type==='edit');
  assert.deepEqual({device:editEvent.device,seq:editEvent.seq,run:editEvent.run,revision:editEvent.revision,
    id:editEvent.id,field:editEvent.field,value:editEvent.value},
    {device:a.device,seq:1,run,revision:3,id:'in2',field:'gain-set',value:-7.5});
  handle({type:'ack',device:a.device,seq:1,ok:true});
  assert.equal((await response).status,200);
});

test('two native-style clients keep separate grants and acknowledgements during guest preview',async t=>{
  // No browser Origin, no cookies. All requests stay on the disposable IPv4 listener.
  const {handle,events,phone,last}=await rig(t);
  const second={...source,id:'in3',label:'Tablet',role:'tablet'};
  const preview={voiceKeys:5,duckReduction:8,programme:{listener:3},pcm:[1,-1]};
  const update=(revision,gain)=>handle({...view,revision,...preview,rows:[
    {...source,...preview,role:['mic'],writable:true},{...second,gain},{...output,panel:'secondary'}
  ]});
  const expected=(writer,revision=4,gain=-6)=>({type:'view',mode:'probe',run,revision,rows:[
    {...source,tag:'IN 02',role:'input',writable:writer==='in2'},
    {...second,tag:'IN 03',gain,writable:writer==='in3'},
    {...output,tag:'A1',writable:false}
  ]});
  update(4,-6);
  const a=await phone(['in2']);
  assert.deepEqual(await a.read(),expected('in2'));
  handle({type:'invite'});
  const b=await phone(['in3']);
  assert.deepEqual(await b.read(),expected('in3'));
  b.approve(['in2','in3','bus.A1']); // A grant is immutable until a fresh pairing.
  const meters={type:'meters',revision:4,peaks:[-8,null,-4]};
  handle({...meters,...preview});
  for (const peer of [a,b]) assert.deepEqual(await peer.read(),meters);
  assert.equal((await a.control({revision:4,id:'in3'})).status,403);
  assert.equal((await b.control({revision:4})).status,403);
  assert.equal((await b.control({revision:4,id:'bus.A1'})).status,403);
  for (const field of ['duck','audition','record','route','panel','start','writable']) {
    assert.equal((await a.control({revision:4,field})).status,400);
  }
  const stale=await a.control();
  assert.equal(stale.status,409);
  assert.deepEqual(await stale.json(),{ok:false,seq:1});
  assert.deepEqual(await a.read(),expected('in2'));
  const edits=()=>events.filter(m=>m.type==='edit');
  assert.equal(edits().length,0);

  // Same sequence on both devices. A late ack for the revoked device must
  // never confirm the other device's in-flight request.
  const first=a.control({revision:4,seq:2});
  const other=b.control({revision:4,seq:2,id:'in3',field:'gain',value:-5});
  for (let i=0;i<200 && edits().length<2;i++) await new Promise(resolve=>setTimeout(resolve,5));
  assert.equal(edits().length,2);
  assert.ok(edits().some(m=>m.seq===2 && m.device===a.device && m.id==='in2'));
  assert.ok(edits().some(m=>m.seq===2 && m.device===b.device && m.id==='in3'));
  handle({type:'revoke',device:a.device});
  const revoked=await first;
  assert.equal(revoked.status,401);
  assert.deepEqual(await revoked.json(),{ok:false,seq:2});
  assert.deepEqual(await a.read(),{type:'closed'});
  handle({type:'ack',device:a.device,seq:2,ok:true});
  assert.equal((await b.control({revision:4,seq:3,id:'in3'})).status,409);
  assert.deepEqual(await b.read(),expected('in3'));
  update(5,-5);
  handle({type:'ack',device:b.device,seq:2,ok:true});
  const accepted=await other;
  assert.equal(accepted.status,200);
  assert.deepEqual(await accepted.json(),{ok:true,seq:2});
  assert.deepEqual(await b.read(),expected('in3',5,-5));
  assert.equal((await a.control({revision:5,seq:3})).status,401);
  assert.equal(edits().length,2);
  assert.ok(last('removed').device===a.device);
});

test('generation mismatch and stale Studio fail closed while the browser is connected',async t=>{
  const {server,handle,phone,advance,events}=await rig(t);
  const a=await phone(['in2']);
  assert.equal((await a.read()).type,'view');
  handle({type:'stop',epoch:2});
  advance(6000);
  handle({type:'meters',revision:3,peaks:[-6,-6]});
  assert.equal((await a.read()).type,'meters');
  advance(7001);
  server.tick();
  assert.equal((await a.read()).type,'closed');
  assert.equal(events.at(-1).type,'stopped');
});
test('replacing or expiring an invitation invalidates it immediately',async t=>{
  const {handle,pair,invitation,advance}=await rig(t);
  const old=invitation();
  handle({type:'invite'});
  assert.equal((await pair('Expired',old)).status,403);
  advance(90000);
  assert.equal((await pair()).status,403);
});
test('pending timeout clears the peer and never grants controls',async t=>{
  const {server,phone,advance,events}=await rig(t);
  const a=await phone();
  advance(60000);
  a.approve(['in2']);
  server.tick();
  assert.equal((await a.read()).type,'closed');
  assert.equal(events.at(-1).type,'stopped');
});
test('a missing stream cannot attach past its grace period, even between ticks',async t=>{
  const {pair,advance,request}=await rig(t);
  const {token}=await (await pair()).json();
  advance(12000);
  const response=await request('/api/v1/events',{headers:{authorization:'Bearer '+token}});
  assert.equal(response.status,401);
});
test('four peers maximum and immediate shutdown on invalid projection',async t=>{
  const {events,phone,handle}=await rig(t);
  for(let i=0;i<4;i++) {
    const client=await phone([]);
    await client.read();
    handle({type:'invite'});
  }
  assert.equal(events.filter(e=>e.type==='invitation').length,4);
  handle({...view,rows:[source,source]});
  assert.equal(events.at(-1).type,'stopped');
});
