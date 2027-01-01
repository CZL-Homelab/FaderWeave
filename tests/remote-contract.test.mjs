// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { EventEmitter } from 'node:events';
import { readFileSync } from 'node:fs';
import { Server } from 'node:net';
import { Readable } from 'node:stream';
import test from 'node:test';
import { createCompanion } from '../services/remote.mjs';

const spec=JSON.parse(readFileSync(new URL('../docs/control-api.openapi.json',import.meta.url),'utf8'));
const {schemas}=spec.components;
const json='application/json', ndjson='application/x-ndjson';
const operation=name=>spec.paths['/api/v1/'+name][name==='events'?'get':'post'];
function resolve(schema) {
  if (!schema.$ref) return schema;
  assert.match(schema.$ref,/^#\/components\/(schemas|responses)\/\w+$/);
  const target=schema.$ref.slice(2).split('/').reduce((node,key)=>node[key],spec);
  assert.ok(target,schema.$ref);
  return target;
}
const request=name=>resolve(operation(name).requestBody.content[json].schema);
const response=(name,status)=>resolve(resolve(operation(name).responses[status]).content[json].schema);
function closed(schema,fields) {
  assert.equal(schema.type,'object');
  assert.equal(schema.additionalProperties,false);
  assert.deepEqual(Object.keys(schema.properties??{}).sort(),[...fields].sort());
  assert.deepEqual([...(schema.required??[])].sort(),[...fields].sort());
}
function variants(schema,key,values) {
  const {propertyName,mapping}=schema.discriminator;
  assert.equal(propertyName,key);
  assert.deepEqual(Object.keys(mapping).sort(),[...values].sort());
  assert.deepEqual(schema.oneOf.map(item=>item.$ref).sort(),Object.values(mapping).sort());
  for (const value of values) {
    const item=resolve({$ref:mapping[value]});
    assert.equal(item.properties[key].const,value);
  }
}

test('the v1 API exposes only four operations and keeps credentials out of URLs',()=>{
  assert.match(spec.openapi,/^3\.1\./);
  assert.deepEqual(spec.servers.map(server=>server.url),['/']);
  assert.deepEqual(Object.keys(spec.paths).sort(),['control','events','leave','pair'].map(name=>'/api/v1/'+name));
  assert.deepEqual(Object.keys(spec.components.securitySchemes),['deviceBearer']);
  const bearer=spec.components.securitySchemes.deviceBearer;
  assert.equal(bearer.type,'http');
  assert.equal(bearer.scheme,'bearer');
  const ids=new Set();
  for (const name of ['control','events','leave','pair']) {
    const op=operation(name);
    assert.deepEqual(Object.keys(spec.paths['/api/v1/'+name]),[name==='events'?'get':'post']);
    assert.equal(op.parameters,undefined);
    assert.equal(op.servers,undefined);
    assert.deepEqual(op.security??spec.security,name==='pair'?[]:[{deviceBearer:[]}]);
    assert.ok(op.operationId && !ids.has(op.operationId));
    ids.add(op.operationId);
    if (name==='events') assert.equal(op.requestBody,undefined);
    else {
      assert.equal(op.requestBody.required,true);
      assert.deepEqual(Object.keys(op.requestBody.content),[json]);
      for (const status of [400,415]) assert.equal(response(name,status),schemas.Empty);
    }
    for (const status of [403,404,429]) assert.equal(response(name,status),schemas.Empty);
  }
  closed(request('pair'),['invite','name']);
  assert.equal(request('pair').properties.invite.writeOnly,true);
  closed(response('pair',201),['token','code']);
  closed(request('leave'),[]);
  closed(response('leave',200),['ok']);
  assert.equal(response('events',401),schemas.Empty);
  assert.equal(response('leave',401),schemas.Empty);
  assert.deepEqual(response('control',401).oneOf.map(resolve),[schemas.Empty,schemas.Rejected]);
});

test('each control edits one granted id, with no writable routes, grants or arbitrary commands',()=>{
  variants(request('control'),'field',['mute','gain','gain-set']);
  for (const schema of request('control').oneOf.map(resolve)) {
    closed(schema,['seq','run','revision','id','field','value']);
    for (const key of ['seq','run','revision']) assert.equal(resolve(schema.properties[key]),schemas.Counter);
    assert.equal(resolve(schema.properties.id),schemas.ChannelId);
  }
  assert.equal(schemas.Counter.minimum,1);
  assert.equal(schemas.Counter.maximum,Number.MAX_SAFE_INTEGER);
  assert.equal(schemas.SetMute.properties.value.type,'boolean');
  assert.equal(resolve(schemas.SetGain.properties.value),schemas.GainDb);
  assert.equal(resolve(schemas.SetGainSet.properties.value),schemas.GainDb);
  assert.equal(schemas.SetGainSet.properties.field.const,'gain-set');
  assert.equal(schemas.GainDb.type,'number');
  assert.deepEqual([schemas.GainDb.minimum,schemas.GainDb.maximum],[-60,12]);
  for (const status of [200,409]) {
    const result=response('control',status);
    closed(result,['ok','seq']);
    assert.equal(result.properties.ok.const,status===200);
  }
});

test('NDJSON discloses only the approved view and revision-indexed peak values',()=>{
  const {content}=operation('events').responses[200];
  assert.deepEqual(Object.keys(content),[ndjson]);
  assert.equal(content[ndjson].schema.type,'string');
  const event=resolve(content[ndjson]['x-ndjson-item-schema']);
  variants(event,'type',['pending','view','meters','ping','closed']);
  for (const schema of [schemas.Pending,schemas.Ping,schemas.Closed]) closed(schema,['type']);
  closed(schemas.View,['type','run','revision','mode','rows']);
  assert.deepEqual(schemas.View.properties.mode.enum,['mix','probe']);
  const rows=schemas.View.properties.rows;
  closed(resolve(rows.items),['id','input','tag','label','role','gain','mute','open','total','writable']);
  const row=schemas.Row.properties;
  assert.equal(resolve(row.id),schemas.ChannelId);
  assert.equal(row.label.maxLength,80);
  for (const count of [row.open,row.total]) assert.deepEqual([count.minimum,count.maximum],[0,8]);
  assert.equal(schemas.Row.properties.writable.readOnly,true);
  assert.equal(schemas.Row.properties.writable.type,'boolean');
  closed(schemas.Meters,['type','revision','peaks']);
  const peaks=schemas.Meters.properties.peaks;
  for (const array of [rows,peaks]) assert.deepEqual([array.type,array.minItems,array.maxItems],['array',1,16]);
  assert.deepEqual(peaks.items.type,['number','null']);
});

// Exercise the actual HTTP handler without binding a port. Keep ephemeral
// pairing data in memory and out of assertion diagnostics.
test('wire records match the contract for a reader and a single-channel controller',async t=>{
  let route,invite,device;
  const edits=[];
  t.mock.method(Server.prototype,'listen',function(_options,ready) {
    route=this.listeners('request')[0];
    Object.defineProperty(this,'listening',{value:true});
    this.close=this.closeAllConnections=()=>{};
    ready();
  });
  const bind='127.0.0.1';
  const service=createCompanion({bind,port:8765},msg=>{
    if (msg.type==='invitation') invite=new URL(msg.url).hash.slice(1);
    if (msg.type==='pending') device=msg.device;
    if (msg.type==='edit') { edits.push(msg); send({type:'ack',device:msg.device,seq:msg.seq,ok:true}); }
  },()=>100);
  t.after(service.stop);
  const send=msg=>service.handle({epoch:1,run:1,...msg});
  const call=async(name,status,token,data)=>{
    const bytes=Buffer.from(data===undefined?'':JSON.stringify(data));
    const req=Readable.from([bytes]);
    req.socket={remoteAddress:bind};
    req.url='/api/v1/'+name;
    req.method=data===undefined?'GET':'POST';
    req.headers={host:new URL(service.origin).host,'content-type':json,'content-length':String(bytes.length)};
    if (token) req.headers.authorization='Bearer '+token;
    const frames=[];
    const res=Object.assign(new EventEmitter(),{
      setHeader(){},
      writeHead(code,headers){ this.status=code; this.media=headers['Content-Type'].split(';')[0]; },
      write(line){
        assert.ok(line.endsWith('\n'));
        const frame=JSON.parse(line);
        const schema=resolve({$ref:schemas.Event.discriminator.mapping[frame.type]});
        closed(schema,Object.keys(frame));
        frames.push(frame);
      },
      end(body){ if (body) this.body=JSON.parse(body); },
      destroy(){ this.destroyed=true; this.emit('close'); }
    });
    await route(req,res);
    assert.equal(res.status,status);
    assert.ok(resolve(operation(name).responses[status]).content[res.media]);
    if (res.media===ndjson) return {frames,stream:res};
    closed(response(name,status),Object.keys(res.body));
    return res.body;
  };
  send({type:'start'});
  const input={id:'in1',input:true,label:'Host',role:'mic',gain:-5,mute:false,open:1,total:1};
  const output={...input,id:'bus.A1',input:false,label:'Program',role:'monitor'};
  send({type:'view',mode:'probe',revision:1,rows:[{...input,target:'hidden'},output]});
  const edit={run:1,revision:1,seq:1,id:input.id,field:'mute',value:true};
  for (const writable of [false,true]) {
    if (writable) send({type:'invite'});
    const invitation=/^[A-Za-z0-9_-]{32}$/;
    assert.equal(request('pair').properties.invite.pattern,invitation.source);
    assert.ok(invitation.test(invite));
    const pair=await call('pair',201,null,{invite,name:'Test controller'});
    const formats={token:/^[A-Za-z0-9_-]{43}$/,code:/^[0-9]{6}$/};
    for (const [key,format] of Object.entries(formats)) {
      assert.equal(schemas.PairResult.properties[key].pattern,format.source);
      assert.ok(format.test(pair[key]));
    }
    let {frames,stream}=await call('events',200,pair.token);
    assert.equal(frames[0].type,'pending');
    await call('control',403,pair.token,edit);
    send({type:'approve',device,ids:writable?[input.id]:[]});
    const {rows}=frames.at(-1);
    for (const row of rows) {
      closed(schemas.Row,Object.keys(row));
      for (const key of ['id','tag','role']) {
        assert.equal(typeof row[key],'string');
        assert.match(row[key],new RegExp(resolve(schemas.Row.properties[key]).pattern));
      }
    }
    assert.deepEqual(rows.map(r=>[r.label,r.writable]),[['Host',writable],['Program',false]]);
    send({type:'meters',revision:1,peaks:[-10,null]});
    assert.deepEqual(frames.at(-1).peaks,[-10,null]);
    await call('control',403,pair.token,{...edit,id:output.id});
    if (writable) {
      for (const invalid of [{field:'route'},{field:'macro'},{writable:true},{field:'gain',value:-1}]) {
        await call('control',400,pair.token,{...edit,...invalid});
      }
      assert.deepEqual(await call('control',200,pair.token,edit),{ok:true,seq:1});
      assert.deepEqual(await call('control',409,pair.token,edit),{ok:false,seq:1});
      await call('control',200,pair.token,{...edit,seq:2,field:'gain',value:-4});
      // An absolute gain-set is independent of the ±1 step: any finite value in
      // [-60, 12] that differs from the current gain, still one request at a time.
      const gainSet={...edit,seq:3,field:'gain-set'};
      for (const value of [13,-61,-5,'2',null]) {
        await call('control',400,pair.token,{...gainSet,value});
      }
      assert.deepEqual(await call('control',200,pair.token,{...gainSet,value:2}),{ok:true,seq:3});
      assert.deepEqual(await call('control',200,pair.token,{...gainSet,seq:4,value:12}),{ok:true,seq:4});
      assert.deepEqual(await call('control',409,pair.token,{...gainSet,seq:4,value:2}),{ok:false,seq:4});
      assert.deepEqual(edits.at(-1),{type:'edit',device,seq:4,run:1,revision:1,id:input.id,field:'gain-set',value:12,time:100,epoch:1});
      // Simulate Node backpressure without ever filling a socket. Drop
      // old meter frames, but never silently lose a permission-bearing view.
      stream.writableNeedDrain=true;
      const size=frames.length;
      for (let i=0;i<32;i++) send({type:'meters',revision:1,peaks:[-i,null]});
      assert.equal(frames.length,size);
      stream.writableNeedDrain=false;
      send({type:'meters',revision:1,peaks:[-3,null]});
      assert.equal(frames.length,size+1);
      assert.deepEqual(frames.at(-1).peaks,[-3,null]);
      stream.writableNeedDrain=true;
      send({type:'view',mode:'probe',revision:2,rows:[output,{...input,gain:-4}]});
      assert.ok(stream.destroyed);
      assert.deepEqual(await call('control',409,pair.token,{...edit,revision:2,seq:3}),{ok:false,seq:3});
      ({frames}=await call('events',200,pair.token));
      assert.equal(frames.length,1);
      assert.equal(frames[0].revision,2);
      assert.deepEqual(frames[0].rows.map(r=>[r.id,r.writable]),[[output.id,false],[input.id,true]]);
      await call('control',403,pair.token,{...edit,revision:2,seq:4,id:output.id});
    } else await call('control',403,pair.token,edit);
    await call('leave',200,pair.token,{});
    assert.equal(frames.at(-1).type,'closed');
    await call('events',401,pair.token);
  }
});
