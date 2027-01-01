// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, editGraph, makePreset, processorId, sameGraph, createNode } from '../packages/routes/workflow.mjs';
import { interviewMix } from '../apps/studio/interview.mjs';
import { controlLink, projection } from '../apps/studio/control.mjs';
import { panelOwner } from '../apps/studio/panel-owner.mjs';

function setup(local = true,telemetry) {
  const mix = studioMix(3,2);
  mix.inputs.forEach((item,i)=>{ item.target = 'i:' + String(i+1).repeat(64); });
  mix.buses.forEach((item,i)=>{ item.target = 'o:' + String(i+4).repeat(64); });
  mix.inputs[0].src = 'private device';
  mix.macros = [{title:'private macro'}];
  const model = {mix,inUse:true,lang:'en',t:key=>key};
  const state = {phase:'running',run:1};
  const messages = [], actions = [], watch = [];
  const storage = {reads:0,writes:0,getItem(){ this.reads++; return null; },setItem(){ this.writes++; }};
  const options = {model,state,editing:()=>model.editing,apply:fn=>{ actions.push(1); fn(); }};
  if (local) {
    options.panel = panelOwner(value=>watch.push(value),storage,telemetry);
    options.post = msg=>messages.push(JSON.parse(msg.slice(5)));
  } else options.send = data=>messages.push(data);
  const link = controlLink(options);
  const view = ()=>messages.findLast(msg=>msg.type==='view');
  const request = body=>link.receive(JSON.stringify({revision:view().revision,time:Date.now(),...body}));
  function panel(op,fields = {},accepted = true) {
    const before = messages.length;
    request({panel:op,...fields});
    assert.equal(messages[before]?.panelResult,accepted,op);
    const recording=view().panel?.cards?.some(card=>card.field==='record') && !view().panel.editing;
    assert.equal(messages.length,before+(recording ? 2 : 1),op);
    return view().panel;
  }
  function save(cards,index = 0) {
    panel('select',{index});
    panel('edit');
    return panel('save',{cards,flow:'grid'});
  }
  const watching = ()=>watch.at(-1) ?? true;
  return {model,state,link,messages,actions,storage,watching,view,request,panel,save};
}

const mute = {id:'in1',field:'mute',value:true};
const gain = {id:'in2',field:'gain',value:-5};

test('A single mute stays current across unrelated changes to gain and sends',()=>{
  const {model,link,request,view,save,messages,actions} = setup();
  link.receive('ready');
  save([['in1','m']]);
  const revision = view().revision, count = messages.length;
  for (const key of ['gain','open','total']) assert.equal(key in view().rows[0],false);
  model.mix.inputs[0].gain++;
  model.mix.edges[0].enabled = !model.mix.edges[0].enabled;
  link.sync();
  assert.equal(messages.length,count);
  request({...mute,revision});
  assert.equal(actions.length,1);
  assert.equal(model.mix.inputs[0].mute,true);
});

test('Only the local pad gets panel state, with explicit profile selection and no mix changes',()=>{
  const {model,link,messages,storage,actions,watching,view,panel} = setup();
  const before = structuredClone(model.mix);
  assert.equal(storage.reads,0);
  link.receive('ready');
  const initial = {index:-1,locked:false,editing:false};
  assert.deepEqual(view().panel,initial);
  assert.equal(watching(),true);
  const selected = panel('select',{index:2});
  assert.deepEqual(selected.cards,[]);
  assert.equal(selected.persistent,true);
  assert.equal(watching(),false);
  assert.equal(panel('edit').editing,true);
  const saved = panel('save',{flow:'grid',cards:[['in1','m'],['in2','G'],['bus.A1','p']]});
  assert.deepEqual(saved,{index:2,locked:false,editing:false,persistent:true,flow:'grid',cards:[
    {id:'in1',field:'mute',readOnly:false},{id:'in2',field:'gain',readOnly:true},
    {id:'bus.A1',field:'peak',readOnly:true}
  ]});
  assert.equal(watching(),true);
  assert.equal(panel('edit').editing,true);
  assert.equal(watching(),false);
  assert.deepEqual(panel('cancel'),saved);
  assert.equal(watching(),true);
  assert.deepEqual(panel('select',{index:0}).cards,[]);
  assert.deepEqual(panel('select',{index:2}),saved);
  assert.deepEqual(panel('select',{index:-1}),initial);
  assert.equal(storage.writes,1);
  assert.deepEqual(actions,[]);
  assert.deepEqual(model.mix,before);
  assert.doesNotMatch(JSON.stringify(messages),/private|[io]:[a-f0-9]{64}|target|macro/);
});

test('Panel edits require a selected, unlocked profile and reject malformed or stale messages atomically',()=>{
  const {link,panel,storage,view,actions} = setup();
  const valid = {flow:'list',cards:[['in1','m']]};
  link.receive('ready');
  panel('save',valid,false);
  panel('edit',{},false);
  for (const index of [-2,3,1.5,'1',null]) panel('select',{index},false);
  panel('select',{index:0,action:'start'},false);
  panel('select',{index:0,time:0},false);
  panel('select',{index:0,revision:view().revision+1},false);
  assert.equal(view().panel.index,-1);
  panel('select',{index:0});
  panel('save',valid,false);
  panel('lock',{value:1},false);
  panel('lock',{value:true});
  panel('edit',{},false);
  panel('save',valid,false);
  panel('lock',{value:false});
  panel('edit');
  for (const cards of [null,{},[['in1','x']],[['in1','m',true]],[['in9','m']],
    [[0,'m']],[['in1','m'],['in1','M']],[['__proto__','m']]]) {
    panel('save',{flow:'list',cards},false);
  }
  panel('save',{...valid,flow:'other'},false);
  panel('save',{...valid,action:'record'},false);
  assert.equal(view().panel.editing,true);
  assert.deepEqual(view().panel.cards,[]);
  assert.equal(storage.writes,0);
  panel('save',valid);
  panel('edit');
  const updated = panel('save',{flow:'grid',cards:[[0,'M']]});
  assert.deepEqual(updated.cards,[{id:'in1',field:'mute',readOnly:true}]);
  assert.equal(storage.writes,2);
  assert.deepEqual(actions,[]);
});

test('Eight explicit bus cards fit the bounded host message and an oversized save never applies',()=>{
  const {model,link,panel,storage,messages,view} = setup();
  model.mix = studioMix(8,8,true);
  link.receive('ready');
  panel('select',{index:1});
  panel('edit');
  const cards = model.mix.buses.map(bus=>[bus.id,'p']);
  const request = JSON.stringify({revision:view().revision,time:Date.now(),panel:'save',flow:'grid',cards});
  assert.ok(Buffer.byteLength(request)<=256);
  const before = messages.length;
  link.receive(request.padEnd(257));
  assert.equal(messages.length,before);
  assert.equal(storage.writes,0);
  link.receive(request);
  assert.equal(view().panelResult,true);
  assert.equal(storage.writes,1);
  assert.deepEqual(view().panel.cards.map(card=>card.id),model.mix.buses.map(bus=>bus.id));
  assert.deepEqual(view().rows.map(row=>row.id),model.mix.buses.map(bus=>bus.id));
});

test('Only visible writable fields can change, with lock, editor and normal Studio guards',()=>{
  const {model,link,request,actions,save,panel,view} = setup();
  link.receive('ready');
  save([['in1','m'],['in2','g'],['in3','M'],['bus.A1','G'],['bus.A2','p']]);
  for (const body of [{...mute,id:'in2'},{...gain,id:'in1'},{...mute,id:'in3'},
    {...gain,id:'bus.A1'},{...mute,id:'bus.A2'},{...gain,value:-3},{...mute,action:'record'}]) request(body);
  panel('lock',{value:true});
  request(mute);
  request(gain);
  panel('lock',{value:false});
  panel('edit');
  request(mute);
  request(gain);
  panel('cancel');
  model.editing = true;
  request(mute);
  model.editing = false;
  assert.deepEqual(actions,[]);
  const revision = view().revision;
  request(mute);
  request({...gain,revision});
  assert.equal(actions.length,1);
  request(gain);
  assert.equal(actions.length,2);
  assert.deepEqual(model.mix.inputs.map(item=>[item.mute,item.gain]),[[true,-6],[false,-5],[false,-6]]);
  assert.ok(model.mix.buses.every(bus=>!bus.mute && bus.gain===-6));
  panel('select',{index:-1});
  request({...mute,id:'in3'});
  assert.equal(actions.length,3);
  assert.equal(model.mix.inputs[2].mute,true);
});

test('A new run or a replaced endpoint cannot consume pending actions before sync',()=>{
  const {model,state,link,request,view,actions,save,panel} = setup();
  link.receive('ready');
  save([['in1','m'],['in2','g']]);
  const revision = view().revision;
  state.run++;
  request(mute);
  link.sync();
  request({...mute,revision});
  assert.equal(view().panel.index,-1);
  panel('select',{index:0});
  const next = view().revision;
  model.mix.inputs[0].target = 'i:' + '6'.repeat(64);
  request(mute);
  link.sync();
  assert.ok(view().revision > next);
  assert.deepEqual(view().panel.cards.map(card=>card.id),[null,'in2']);
  request(mute);
  assert.deepEqual(actions,[]);
  request(gain);
  assert.equal(actions.length,1);
  assert.equal(model.mix.inputs[0].mute,false);
  state.phase = 'closing';
  request({...gain,value:-4});
  link.sync();
  assert.deepEqual(view().rows,[]);
  assert.equal(actions.length,1);
});

test('An endpoint swap during editing invalidates the entire pending layout save',()=>{
  const {link,panel,view,storage,model,actions} = setup();
  link.receive('ready');
  panel('select',{index:0});
  panel('edit');
  assert.ok(view().rows.every(row=>Object.keys(row).every(key=>['id','tag','label'].includes(key))));
  model.mix.inputs[0].target = 'i:' + '9'.repeat(64);
  panel('save',{flow:'list',cards:[['in1','m']]},false);
  assert.equal(view().panel.editing,false);
  assert.deepEqual(view().panel.cards,[]);
  assert.equal(storage.writes,0);
  assert.deepEqual(actions,[]);
});

test('Single mute, edit and off stop panel meters. Only resolved peaks are sent in card order',t=>{
  let now = 1000;
  t.mock.method(performance,'now',()=>now);
  const {link,model,messages,watching,panel,save} = setup();
  const levels = {in1:{l:-12,r:-2},in2:{l:-10,r:-8},in3:{l:-1,r:-3},'bus.A2':{l:-6,r:-9}};
  link.receive('ready');
  save([['in1','m']]);
  assert.equal(watching(),false);
  let before = messages.length;
  link.meters(levels);
  link.meters(null);
  assert.equal(messages.length,before);
  save([['bus.A2','p'],['in1','m'],['in2','p'],['in3','p']],1);
  assert.equal(watching(),true);
  model.mix.inputs[2].target = '';
  link.sync();
  now += 100;
  link.meters(levels);
  assert.deepEqual(messages.at(-1).peaks,[-6,-8]);
  before = messages.length;
  now += 99;
  link.meters(levels);
  assert.equal(messages.length,before);
  now++;
  link.meters(levels);
  assert.equal(messages.length,before);
  now += 600;
  link.meters(levels);
  assert.equal(messages.length,before+1);
  now += 100;
  link.meters({in2:levels.in2});
  assert.deepEqual(messages.at(-1).peaks,[null,-8]);
  now += 1200;
  link.meters(null);
  assert.deepEqual(messages.at(-1).peaks,[null,null]);
  // The first real frame may arrive in the very same tick as expiry.
  link.meters(levels);
  assert.deepEqual(messages.at(-1).peaks,[-6,-8]);
  before = messages.length;
  now += 99;
  link.meters({in2:levels.in2});
  assert.equal(messages.length,before);
  now++;
  link.meters({in2:levels.in2});
  assert.deepEqual(messages.at(-1).peaks,[null,-8]);
  panel('edit');
  assert.equal(watching(),false);
  before = messages.length;
  now += 100;
  link.meters(levels);
  assert.equal(messages.length,before);
  panel('cancel');
  assert.equal(watching(),true);
  panel('select',{index:0});
  assert.equal(watching(),false);
  link.receive('off');
  assert.equal(watching(),true);
  before = messages.length;
  link.meters(null);
  assert.equal(messages.length,before);
});

test('Compressor gain reduction cards carry the live reading or unavailable',t=>{
  let now = 1000;
  t.mock.method(performance,'now',()=>now);
  const {link,messages,save} = setup();
  const levels = {in1:{l:-12,r:-2,reduction:-6.5},in2:{l:-10,r:-8},in3:{l:-1,r:-3}};
  link.receive('ready');
  save([['in1','R'],['in2','R'],['in3','p']]);
  now += 100;
  link.meters(levels);
  assert.deepEqual(messages.at(-1).peaks,[-6.5,null,-1]);
  now += 100;
  link.meters({in1:{l:-12,r:-2},in2:{l:-10,r:-8,reduction:0},in3:{l:-1,r:-3}});
  assert.deepEqual(messages.at(-1).peaks,[null,0,-1]);
  now += 1200;
  link.meters(null);
  assert.deepEqual(messages.at(-1).peaks,[null,null,null]);
});

test('Phone-style links keep the original wire schema and ignore injected panel operations',()=>{
  const {model,state,link,request,view,messages,storage,actions} = setup(false);
  link.receive('ready');
  const initial = {type:'view',revision:view().revision,...projection(model,state)};
  assert.deepEqual(view(),initial);
  for (const body of [{panel:'select',index:1},{panel:'edit'},{panel:'lock',value:true},
    {panel:'save',flow:'list',cards:[['in1','m']]},{...mute,panel:'edit'}]) request(body);
  assert.ok(messages.every(msg=>!('panel' in msg) && !('panelResult' in msg)));
  assert.deepEqual(view(),initial);
  assert.equal(storage.reads,0);
  assert.deepEqual(actions,[]);
  request(mute);
  assert.equal(actions.length,1);
  link.meters({in1:{l:-10,r:-12}});
  assert.deepEqual(messages.at(-1),{type:'meters',revision:view().revision,peaks:[-10,null,null,null,null]});
});

test('Ten synthetic seconds keep eight stereo or status cards within the peak-only message budget',t=>{
  let now=0;
  t.mock.method(performance,'now',()=>now);
  const mix=interviewMix();
  const ids=[...mix.inputs,...mix.buses].map(item=>item.id);
  const frames=Array.from({length:16},(_,i)=>Object.fromEntries(ids.map((id,k)=>
    [id,{l:-28+i-k,r:-29+i-k,limited:false,fullScale:false}])));
  const status=[['in2','s'],['in2','c'],['bus.A1','c'],['in2:A1','t'],
    ['bus.A1','f'],['studio','r'],['studio','k'],['studio','u']];
  for (const cards of [[],[['in1','m']],ids.slice(0,8).map(id=>[id,'p']),ids.slice(0,8).map(id=>[id,'s']),status]) {
    for (const [step,moving,budget] of [[40,true,84],[40,false,14],[125,true,80]]) {
      const {link,model,save,messages}=setup();
      model.mix=mix;
      const tick=i=>{ now+=step; link.meters(frames[moving ? i%16 : 0],7.5); };
      const run=()=>{
        const start=messages.length;
        for (let i=0;i<10000/step;i++) tick(i);
        return messages.slice(start).filter(message=>message.type==='meters');
      };
      assert.equal(run().length,0);
      link.receive('ready');
      if (cards.length) save(cards);
      const expected=cards.length===1 ? 0 : budget;
      const updates=run();
      assert.equal(updates.length,expected);
      if (expected) assert.equal(updates[0].peaks.length,cards===status ? 4 : cards.length || ids.length);
      link.receive('off');
      assert.equal(run().length,0);
      link.receive('ready');
      assert.equal(run().length,expected);
    }
  }
});

test('A panel send tracks both assignments, routes and rack metadata without exposing notes or granting writes',()=>{
  const {link,model,view,save,request,actions,storage} = setup();
  const edge = model.mix.edges[0];
  edge.enabled = true;
  model.mix.racks = {[edge.id]:{bypass:false,nodes:[
    {kind:'gain',values:[-1],bypass:true},{kind:'note',text:'private text'},{kind:'source'}
  ]}};
  link.receive('ready');
  save([['in1','a'],[edge.id,'t'],[edge.id,'f']]);
  assert.deepEqual(view().rows[0].paths,[1,1]);
  assert.deepEqual(view().rows[1].send,{enabled:true,open:true,gain:0});
  assert.deepEqual(view().rows[1].effects,{total:1,bypassed:1,bypass:false});
  assert.doesNotMatch(JSON.stringify(view()),/private|values|target/);
  request({...mute,id:edge.id});
  request(mute);
  request({...gain,id:edge.id});
  assert.deepEqual(actions,[]);
  model.mix.inputs[0].mute=true;
  link.sync();
  assert.deepEqual(view().rows[0].paths,[0,1]);
  assert.equal(view().rows[1].send.open,false);
  model.mix.buses[0].target='o:'+'a'.repeat(64);
  link.sync();
  assert.deepEqual(view().panel.cards.map(c=>c.id),['in1',null,null]);
  assert.equal(storage.writes,1);
});

test('Two independent peaks, full scale before rounding, a limiter event between frames, and opt-in load',t=>{
  let time=200;
  t.mock.method(performance,'now',()=>time);
  const subscriptions=[];
  const {link,save,messages,panel} = setup(true,{load:(...args)=>subscriptions.push(args)});
  link.receive('ready');
  save([['in1','s'],['in1','c'],['bus.A1','c'],['studio','u']]);
  const input={l:0,r:-18,fullScale:false,limited:false};
  const output={l:-1,r:-3,fullScale:false,limited:false};
  const tick=(load=12.8)=>link.meters({in1:input,'bus.A1':output},load);
  tick();
  assert.deepEqual(messages.at(-1).peaks,[[0,-18],0,0,12.8]);
  time+=25;
  input.fullScale=output.limited=true;
  tick();
  input.fullScale=output.limited=false;
  time+=75;
  tick();
  assert.deepEqual(messages.at(-1).peaks,[[0,-18],1,2,12.8]);
  const count=messages.length;
  time+=110;
  tick();
  assert.equal(messages.length,count);
  time+=1000;
  tick(101);
  assert.deepEqual(messages.at(-1).peaks,[[0,-18],0,0,null]);
  time+=100;
  link.meters({in1:{l:-10}});
  assert.deepEqual(messages.at(-1).peaks,[null,null,null,null]);
  link.meters(null);
  assert.deepEqual(messages.at(-1).peaks,[null,null,null,null]);
  panel('lock',{value:true});
  panel('lock',{value:false});
  panel('edit');
  panel('cancel');
  link.receive('off');
  link.receive('ready');
  panel('select',{index:1});
  assert.deepEqual(subscriptions,[true,false,true,false,true,false].map(value=>[1,value]));
});

test('Transport changes do not invalidate mute. The local status projection contains counts only',()=>{
  let take=null;
  const {link,state,view,save,messages,request,actions,panel}=setup(true,{take:()=>take});
  state.busy=['private shortcut'];
  state.globalCount=2;
  state.unassignedKeys=true;
  link.receive('ready');
  save([['studio','r'],['studio','k'],['in1','m']]);
  const revision=view().revision;
  assert.deepEqual(view().rows[0].keys,{active:2,busy:1,missing:true});
  assert.equal(messages.at(-1).take,null);
  take={phase:'recording',bus:'A1',time:'00:01:13'};
  link.record();
  const count=messages.length;
  link.record();
  assert.equal(messages.length,count);
  assert.deepEqual(messages.at(-1),{type:'record',revision,take});
  request({revision,id:'studio',field:'record',value:true});
  assert.deepEqual(actions,[]);
  request({...mute,revision});
  assert.equal(actions.length,1);
  state.keysAvailable=false;
  link.sync();
  assert.equal(view().rows[0].keys,null);
  state.keysAvailable=true;
  state.checkingKeys=true;
  link.sync();
  assert.equal(view().rows[0].keys,'pending');
  assert.doesNotMatch(JSON.stringify(messages),/private|shortcut/);
  panel('select',{index:1});
  const before=messages.length;
  take=null;
  link.record();
  assert.equal(messages.length,before);
});

test('The owner refuses incompatible field/node pairs and protects an open draft',()=>{
  const {link,view,panel,storage}=setup();
  link.pick('in2');
  link.receive('ready');
  assert.equal(view().panel.pick,'in2');
  link.pick('in1');
  assert.equal(view().panel.pick,'in2');
  for (const card of [['studio','m'],['studio','t'],['in1','r'],['in1','f'],['in1:A1','g'],
    ['in1:A1','p'],['bus.A1','k'],['in2:A5','t'],['studio','__proto__']]) {
    panel('save',{flow:'list',cards:[card]},false);
  }
  assert.equal(storage.writes,0);
  panel('cancel');
  panel('lock',{value:true});
  link.pick('in2');
  assert.equal(view().panel.editing,false);
  assert.equal(view().panel.locked,true);
});

test('Only selected settings and bypass flags reach a processor card. Hidden edits cannot retarget it',()=>{
  let reads=0;
  const {model,link,save,panel,messages,view,request,actions,watching}=setup(true,{take:()=>{ reads++; return null; }});
  const rack=makePreset('stream');
  rack.nodes.push({...createNode(rack,'note',0,0),text:'private annotation'});
  const effect=rack.nodes.find(node=>node.kind==='compressor');
  const id=processorId(effect);
  assert.ok(sameGraph(editGraph(rack),rack));
  assert.ok(!sameGraph(structuredClone(rack),rack));
  assignRacks(model.mix,{'bus.A1':rack});
  assert.equal(link.pick(id),true);
  link.receive('ready');
  assert.equal(view().panel.pick,id);
  assert.equal(view().panel.processors.length,4);
  assert.equal(watching(),false);
  assert.doesNotMatch(JSON.stringify(view()),/private|text|values|bypass|links/);
  panel('cancel');
  save([[id,'v1'],[id,'v5']]);
  assert.deepEqual(view().rows,[{id,bypass:false,rackBypass:false,param1:2,param5:8}]);
  assert.ok(view().panel.cards.every(card=>card.readOnly));
  assert.ok(!view().panel.processors);
  const count=messages.length;
  for (let i=0;i<250;i++) {
    link.meters({'bus.A1':{l:-i,r:-10}},50);
    link.record();
  }
  model.mix.racks['bus.A1'].nodes.find(n=>n.kind==='compressor').values[0]=-24;
  link.sync();
  assert.equal(reads,0);
  assert.equal(messages.length,count);
  for (const [field,value] of [['param1',4],['gain',1],['mute',true],['bypass',true]]) request({id,field,value});
  assert.equal(actions.length,0);
  link.receive('off');
  const fresh=structuredClone(rack);
  assignRacks(model.mix,{'bus.A1':fresh});
  link.receive('ready');
  assert.equal(watching(),false);
  assert.equal(view().rows.length,0);
  assert.deepEqual(view().panel.cards.map(card=>card.id),[null,null]);
  assert.equal(link.pick(id),false);
  panel('edit');
  const invalid=cards=>panel('save',{flow:'list',cards},false);
  invalid([[id,'v1']]);
  invalid([[view().panel.processors[0].id,'v5']]);
  invalid([['bus.A1','v1']]);
  invalid([[0,'v1'],[0,'v1']]);
});

test('A 64-processor editor stays inside the host limits. Eight visible settings never request meters',()=>{
  const {model,link,view,panel,watching,messages}=setup();
  model.mix=studioMix(8,8,true);
  const racks=Object.fromEntries(model.mix.edges.slice(0,16).map(e=>[e.id,makePreset('stream')]));
  assignRacks(model.mix,racks);
  link.receive('ready');
  panel('select',{index:0});
  const list=panel('edit').processors;
  assert.equal(list.length,64);
  assert.ok(JSON.stringify(view()).length+5<=16384);
  const cards=list.filter(p=>p.kind==='compressor').slice(0,8).map(p=>[p.id,'v0']);
  const worst=JSON.stringify({revision:999999999,time:Date.now(),panel:'save',flow:'grid',
    cards:cards.map(([,code])=>['xzzzzzzzzz',code])});
  assert.ok(worst.length<=256);
  panel('save',{flow:'grid',cards});
  assert.equal(view().rows.length,8);
  assert.equal(watching(),false);
  const before=messages.length;
  for (let i=0;i<250;i++) link.meters({},i%100);
  assert.equal(messages.length,before);
  for (const visible of [false,true]) {
    if (!visible) link.receive('off');
    for (const rack of Object.values(racks)) rack.nodes.find(n=>n.kind==='compressor').values[0]=visible ? -32 : -26;
    assignRacks(model.mix,racks);
    link.sync();
    if (!visible) {
      assert.equal(messages.length,before);
      link.receive('ready');
    }
    assert.equal(watching(),false);
    assert.ok(view().rows.every(row=>row.param0===(visible ? -32 : -26)));
  }
  assert.equal(messages.length,before+2);
  assert.ok(messages.every(msg=>msg.type!=='meters'));
});

test('Locate rechecks one visible card and never trusts a rack address or an earlier window',()=>{
  const jumps=[];
  const {model,state,link,view,save,request,panel,actions,watching}=setup(true,{
    locate:target=>{jumps.push(target);return 'located';}
  });
  const scope='in1:A1', rack=makePreset('sixband');
  assignRacks(model.mix,{[scope]:rack});
  const id=processorId(rack.nodes.find(n=>n.id==='n3'));
  const other=processorId(rack.nodes.find(n=>n.id==='n4'));
  const locate={panel:'locate',id,field:'param1'};
  link.receive('ready');
  save([[id,'v1']]);
  const original=structuredClone(model.mix);
  for (const overrides of [{id:other},{field:'param0'},{id:'n3'},{node:'n3'},{scope},{action:'start'},{time:0}]) {
    request({...locate,...overrides});
    assert.equal(view().panelResult,false);
  }
  const prior=view().revision;
  link.receive('ready');
  request({...locate,revision:prior});
  assert.equal(view().reveal,'stale');
  panel('lock',{value:true});
  request(locate);
  assert.equal(view().reveal,'locked');
  panel('lock',{value:false});
  panel('edit');
  request(locate);
  assert.equal(view().reveal,'stale');
  panel('cancel');
  panel('select',{index:2});
  request(locate);
  panel('select',{index:0});
  assert.deepEqual(jumps,[]);
  const revision=view().revision;
  request(locate);
  assert.equal(view().reveal,'located');
  request({...locate,revision});
  assert.equal(view().reveal,'stale');
  assert.deepEqual(jumps,[{id,scope,kind:'eq',node:'n3',index:1}]);
  assert.deepEqual(model.mix,original);
  assert.equal(watching(),false);
  link.receive('off');
  request(locate);
  link.receive('ready');
  // Same addresses and values, replaced with no intermediate UI update.
  assignRacks(model.mix,{[scope]:makePreset('sixband')});
  request(locate);
  assert.equal(view().reveal,'stale');
  assert.equal(view().panel.cards[0].id,null);
  assignRacks(model.mix,{[scope]:rack});
  link.sync();
  model.mix.buses[0].target='o:'+'8'.repeat(64);
  request(locate);
  assert.equal(view().reveal,'stale');
  state.run++;
  request(locate);
  assert.equal(jumps.length,1);
  assert.deepEqual(actions,[]);
});
