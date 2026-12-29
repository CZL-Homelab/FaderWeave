// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { panelLayouts } from '../apps/studio/panel-layout.mjs';
import { interviewMix } from '../apps/studio/interview.mjs';
import { studioMix, loadScene, saveScene, plan } from '../packages/routes/studio.mjs';
import { arrange, assignRacks, editGraph, makePreset, mixSnapshot, processorId, withRecorder } from '../packages/routes/workflow.mjs';

function memory(raw = null) {
  return {raw,reads:0,writes:0,
    getItem(key) { assert.equal(key,'fw.studio.panel.v1'); this.reads++; return this.raw; },
    setItem(key,value) { assert.equal(key,'fw.studio.panel.v1'); this.writes++; this.raw=value; }
  };
}

function assigned() {
  const mix = studioMix(2,1);
  mix.inputs[0].target = 'i:' + '1'.repeat(64);
  mix.inputs[1].target = 'l:' + '2'.repeat(64);
  mix.buses[0].target = 'o:' + '3'.repeat(64);
  return mix;
}
const mute = ['in1','mute',false], gain = ['in1','gain',true], peak = ['bus.A1','peak',false];
const ids = (store,mix,run = 1) => store.snapshot(mix,run).layouts[0].cards.map(card=>card.id);

test('Panel saves three independent local layouts lazily, with no mix state or identifying details in projections',()=>{
  const storage = memory(), store = panelLayouts(storage), mix = assigned();
  mix.inputs[0].alias = 'private alias';
  mix.inputs[0].src = 'private device';
  mix.macros = [{title:'private macro'}];
  mix.recording = {path:'private.wav'};
  const original = structuredClone(mix);
  assert.equal(storage.reads,0);
  const empty = {flow:'list',cards:[]};
  assert.deepEqual(store.snapshot(mix,1),{persistent:true,layouts:[empty,empty,empty]});
  assert.equal(storage.writes,0);
  assert.equal(store.save(mix,1,0,[mute,gain,peak],'grid'),true);
  assert.equal(store.save(mix,1,2,[mute],'list'),true);
  assert.equal(storage.reads,1);
  assert.doesNotMatch(storage.raw,/private|macro|recording|path|alias|\.wav/);
  assert.deepEqual(mix,original);
  const reopened = panelLayouts(storage);
  const view = reopened.snapshot(assigned(),2);
  const first = {id:'in1',field:'mute',readOnly:false};
  assert.deepEqual(view,{persistent:true,layouts:[
    {flow:'grid',cards:[first,{id:'in1',field:'gain',readOnly:true},{id:'bus.A1',field:'peak',readOnly:true}]},
    empty,{flow:'list',cards:[first]}
  ]});
  view.layouts[0].cards[0].id = 'in2';
  assert.deepEqual(ids(reopened,mix),['in1','in1','bus.A1']);
  assert.equal(reopened.save(mix,2,0,[],'list'),true);
  assert.deepEqual(reopened.snapshot(mix,2).layouts,[empty,empty,{flow:'list',cards:[first]}]);
});

test('A horizontal layout survives reopening without changing either neighboring profile',()=>{
  const storage=memory(), store=panelLayouts(storage), mix=assigned();
  assert.ok(store.save(mix,1,0,[mute],'list'));
  assert.ok(store.save(mix,1,1,[gain,peak],'row'));
  assert.ok(store.save(mix,1,2,[peak],'grid'));
  const {layouts}=panelLayouts(storage).snapshot(mix,2);
  assert.deepEqual(layouts.map(l=>l.flow),['list','row','grid']);
  assert.deepEqual(layouts[1].cards.map(c=>c.field),['gain','peak']);
  assert.ok(layouts[1].cards.every(c=>c.readOnly));
});

test('Panel matches slot, role and endpoint, never a reused name or a different slot',()=>{
  const store = panelLayouts(memory()), mix = assigned();
  assert.ok(store.save(mix,1,0,[mute,peak],'list'));
  assert.deepEqual(ids(store,null,0),[null,null]);
  for (const run of [0,-1,1.5,NaN,'1']) assert.deepEqual(ids(store,mix,run),[null,null]);
  for (const change of [
    m=>m.inputs.shift(),
    m=>m.inputs[0].target='',
    m=>m.inputs[0].target='i:' + '4'.repeat(64),
    m=>m.inputs[0].role='music',
    m=>m.inputs[0].pending=true,
    m=>m.inputs[0].target=m.inputs[1].target,
    m=>m.inputs[1].target=m.inputs[0].target,
    m=>m.inputs[1].id='in1',
    m=>{ m.inputs[0].alias='Guest'; m.inputs[1].alias=' guest '; },
    m=>{ [m.inputs[0].target,m.inputs[1].target]=[m.inputs[1].target,m.inputs[0].target]; }
  ]) {
    const altered = assigned();
    change(altered);
    assert.deepEqual(ids(store,altered),[null,'bus.A1']);
  }
  mix.inputs[1].target = mix.buses[0].target.replace('o:','l:');
  assert.deepEqual(ids(store,mix),['in1',null]);
  assert.equal(store.save(mix,1,0,[peak],'list'),false);
  assert.equal(store.save(mix,1,0,[['in2','mute',false]],'list'),false);
});

test('Panel can reorder a stale card without silently binding the replacement endpoint',()=>{
  const storage = memory(), store = panelLayouts(storage), mix = assigned();
  assert.ok(store.save(mix,1,0,[mute,peak],'grid'));
  mix.inputs[0].target = 'i:' + '4'.repeat(64);
  assert.ok(store.save(mix,2,0,[[1,'peak',true],[0,'mute',true]],'list'));
  const reopened = panelLayouts(storage);
  assert.deepEqual(ids(reopened,mix,2),['bus.A1',null]);
  assert.deepEqual(ids(reopened,assigned(),3),['bus.A1','in1']);
  assert.ok(reopened.save(mix,2,0,[[0,'peak',true],mute],'list'));
  assert.deepEqual(ids(reopened,mix,2),['bus.A1','in1']);
  assert.deepEqual(ids(reopened,assigned(),3),['bus.A1',null]);
});

test('Process references expire across runs and reloads, including after editing another profile',()=>{
  const storage = memory(), store = panelLayouts(storage), mix = assigned();
  mix.inputs[0].target = 'a:12345:67890';
  assert.ok(store.save(mix,7,0,[mute,peak],'grid'));
  assert.ok(store.save(mix,7,1,[peak],'list'));
  assert.doesNotMatch(storage.raw,/12345|67890/);
  assert.deepEqual(ids(store,mix,7),['in1','bus.A1']);
  assert.deepEqual(ids(panelLayouts(storage),mix,7),[null,'bus.A1']);
  mix.inputs[0].target = 'a:12345:67891';
  assert.deepEqual(ids(store,mix,7),[null,'bus.A1']);
  mix.inputs[0].target = 'a:12345:67890';
  assert.deepEqual(ids(store,mix,8),[null,'bus.A1']);
  assert.ok(store.save(mix,8,0,[[0,'mute',false]],'list'));
  assert.deepEqual(ids(store,mix,8),[null]);
});

test('Interview, silent test and real controls stay separate, including same-sized templates',()=>{
  const storage = memory(), store = panelLayouts(storage);
  assert.ok(store.save(interviewMix(),1,0,[mute,peak],'list'));
  const reopened = panelLayouts(storage);
  assert.deepEqual(ids(reopened,interviewMix(),2),['in1','bus.A1']);
  assert.deepEqual(ids(reopened,assigned()),[null,null]);
  const silent = studioMix(5,4,true);
  assert.deepEqual(ids(reopened,silent),[null,null]);
  assert.ok(reopened.save(silent,3,0,[mute,peak],'grid'));
  assert.deepEqual(ids(panelLayouts(storage),silent,4),['in1','bus.A1']);
  assert.deepEqual(ids(reopened,interviewMix()),[null,null]);
  assert.deepEqual(ids(reopened,studioMix(4,2,true)),[null,null]);
  silent.probe = false;
  assert.deepEqual(ids(reopened,silent),[null,null]);
  assert.equal(reopened.save(silent,4,0,[mute],'list'),false);
});

test('Panel rejects malformed or duplicate changes atomically and enforces the card limit',()=>{
  const storage = memory(), store = panelLayouts(storage), mix = studioMix(8,8,true);
  const full = mix.inputs.map(item=>[item.id,'gain',false]);
  assert.ok(store.save(mix,1,0,full,'grid'));
  const before = store.snapshot(mix,1);
  for (const index of [null,'1',-1,0.5,3]) assert.equal(store.save(mix,1,index,[mute],'grid'),false);
  for (const entries of [null,'[]',{},[null],[...full,peak],[mute,mute],[[0,'gain',false],gain],
    [[0,'mute',false]],[[8,'gain',false]],[[-1,'gain',true]],[[0.5,'gain',true]],
    [['in1','mute']],[[...mute,'path']],[['in1','solo',true]],[['in1','gain',1]],
    [['in9','mute',true]],[['__proto__','mute',true]],[[{},'mute',false]]]) {
    assert.equal(store.save(mix,1,0,entries,'list'),false);
  }
  assert.equal(store.save(mix,1,0,[mute],'other'),false);
  assert.equal(store.save(mix,1,1,[[0,'gain',true]],'grid'),false);
  assert.equal(store.save(mix,0,0,[mute],'grid'),false);
  assert.equal(storage.writes,1);
  assert.deepEqual(store.snapshot(mix,1),before);
});

test('Invalid or oversized stored data is ignored in full without writing on read',()=>{
  const storage = memory(), mix = assigned();
  panelLayouts(storage).save(mix,1,0,[mute],'grid');
  const raw = storage.raw, value = JSON.parse(raw), layout = value.layouts[0], card = layout.cards[0];
  const replace = patch=>JSON.stringify({...value,layouts:[{...layout,cards:[{...card,...patch}]},...value.layouts.slice(1)]});
  for (const malformed of ['{','null',' '.repeat(8192)+raw,
    JSON.stringify({...value,v:2}),JSON.stringify({...value,path:'secret'}),
    JSON.stringify({...value,layouts:[layout]}),raw.replace('grid','other'),
    raw.replace(JSON.stringify(card),JSON.stringify(card)+','+JSON.stringify(card)),
    replace({role:'private'}),replace({id:'in9'}),replace({field:'record'}),
    replace({source:'a:123:456'}),replace({source:{run:1,target:'a:123:456'}}),
    replace({source:'probe0'}),replace({path:'private'}),replace({readOnly:1}),replace({field:'peak'})
  ]) {
    const other = memory(malformed);
    assert.deepEqual(ids(panelLayouts(other),mix),[]);
    assert.equal(other.writes,0);
  }
});

test('Blocked storage keeps edits in memory, and a successful later write saves all layouts',()=>{
  const mix = assigned();
  for (const blocked of [null,{getItem(){ throw Error('access denied'); }}]) {
    const store = panelLayouts(blocked);
    assert.ok(store.save(mix,1,0,[mute],'list'));
    assert.equal(store.snapshot(mix,1).persistent,false);
    assert.deepEqual(ids(store,mix),['in1']);
  }
  const storage = memory(), write = storage.setItem, store = panelLayouts(storage);
  storage.setItem = ()=>{ throw Error('quota'); };
  assert.ok(store.save(mix,1,0,[mute],'list'));
  assert.equal(store.snapshot(mix,1).persistent,false);
  storage.setItem = write;
  assert.ok(store.save(mix,1,2,[peak],'grid'));
  assert.equal(store.snapshot(mix,1).persistent,true);
  assert.deepEqual(ids(panelLayouts(storage),mix),['in1']);
});

test('Send references validate both sides on reload. Process IDs never survive as nested fields',()=>{
  const storage=memory(), store=panelLayouts(storage), mix=assigned();
  mix.inputs[1].target='a:932:123456';
  const cards=[['in1:A1','send',false],['in2:A1','effects',false],['studio','load',false]];
  assert.ok(store.save(mix,1,0,cards,'grid'));
  assert.deepEqual(ids(store,mix),['in1:A1','in2:A1','studio']);
  assert.doesNotMatch(storage.raw,/932|123456/);
  assert.ok(store.snapshot(mix,1).layouts[0].cards.every(c=>c.readOnly));
  assert.deepEqual(ids(panelLayouts(storage),mix),['in1:A1',null,'studio']);
  mix.buses[0].target='o:'+'4'.repeat(64);
  assert.deepEqual(ids(store,mix),[null,null,'studio']);
  const value=JSON.parse(storage.raw);
  value.layouts[0].cards[0].from.id='in2';
  assert.deepEqual(ids(panelLayouts(memory(JSON.stringify(value))),mix),[]);
});

test('Three full layouts fit the on-disk size bound even for pairs of device fingerprints',()=>{
  const storage=memory(), store=panelLayouts(storage), mix=studioMix(8,8);
  mix.inputs.forEach((row,i)=>row.target='i:'+String(i).repeat(64));
  mix.buses.forEach((row,i)=>row.target='o:'+String(i).repeat(64));
  const cards=mix.inputs.map((row,i)=>[row.id+':'+mix.buses[i].code,'effects',true,['Example Name','l']]);
  for(let index=0;index<3;index++) assert.ok(store.save(mix,1,index,cards,'list'));
  assert.ok(storage.raw.length<=8192);
  assert.deepEqual(panelLayouts(storage).snapshot(mix,2),store.snapshot(mix,1));
});

test('Short names and sizes survive reload without granting writes, identifying a node or changing bindings',()=>{
  const storage=memory(), store=panelLayouts(storage), mix=assigned();
  const graph=makePreset('sixband');
  assignRacks(mix,{'bus.A1':graph});
  const id=processorId(graph.nodes.find(n=>n.id==='n3'));
  const look=['语音 EQ','s'];
  assert.ok(store.save(mix,1,0,[[id,'param1',false,look],[...gain,['Headset','l']]],'grid'));
  look[0]='Changed';
  const view=panelLayouts(storage).snapshot(mix,1);
  const [fx,channel]=view.layouts[0].cards;
  assert.equal(fx.id,null);
  assert.equal(fx.readOnly,true);
  assert.deepEqual(fx.look,['语音 EQ','s']);
  assert.equal(channel.readOnly,true);
  assert.deepEqual(channel.look,['Headset','l']);
  const valid=storage.raw;
  for (const bad of [[1,'m'],['No','xx'],['<img>','l'],['A'.repeat(13),'s'],['A\nB','m'],
    ['A\u202e','m'],['A','m',1],{size:1},false]) {
    assert.equal(store.save(mix,1,0,[[0,'param1',false,bad]],'list'),false);
    assert.equal(storage.raw,valid);
    const malformed=JSON.parse(valid);
    malformed.layouts[0].cards[0].look=bad;
    assert.deepEqual(ids(panelLayouts(memory(JSON.stringify(malformed))),mix),[]);
  }
  assert.ok(store.save(mix,1,0,[[0,'param1',false,['Width','l']]],'list'));
  assert.equal(store.snapshot(mix,1).layouts[0].cards[0].id,id);
  assignRacks(mix,{'bus.A1':makePreset('sixband')});
  assert.deepEqual(ids(store,mix),[null]);
});

test('A band follows edit history and reordering. A new graph, device or run cannot inherit the binding',()=>{
  const storage=memory(), store=panelLayouts(storage), mix=assigned();
  const scope='in1:A1', graph=makePreset('sixband');
  assignRacks(mix,{[scope]:graph});
  const band=graph.nodes.find(n=>n.id==='n3');
  const id=processorId(band);
  const before=plan(mix);
  assert.ok(store.save(mix,1,0,[[id,'param0',false],[id,'param2',true],mute],'grid'));
  assert.deepEqual(ids(store,mix),[id,id,'in1']);
  const saved=JSON.parse(storage.raw).layouts[0].cards;
  assert.deepEqual(saved[0],{id:null,field:'param0',fx:{scope,node:'n3',kind:'eq'},readOnly:true});
  assert.doesNotMatch(JSON.stringify(saved.slice(0,2)),/source|target|[io]:[0-9a-f]{64}|values|620/);
  assert.deepEqual(plan(mix),before);
  const next=editGraph(mix.racks[scope]);
  next.nodes.reverse();
  next.nodes.find(node=>node.id==='n3').values[0]=1100;
  assignRacks(mix,{[scope]:arrange(next),'bus.A1':withRecorder(makePreset('stream'))});
  assert.deepEqual(ids(store,mixSnapshot(mix)),[id,id,'in1']);
  assert.deepEqual(ids(store,mix,2),[null,null,'in1']);
  assert.deepEqual(ids(store,loadScene(saveScene(mix,'Other scene'))),[null,null,'in1']);
  assert.deepEqual(ids(panelLayouts(storage),mix),[null,null,'in1']);
  mix.buses[0].target='o:'+'8'.repeat(64);
  assert.deepEqual(ids(store,mix),[null,null,'in1']);
  mix.buses[0].target='o:'+'3'.repeat(64);
  assignRacks(mix,{[scope]:makePreset('sixband')});
  assert.deepEqual(ids(store,mix),[null,null,'in1']);
  assert.equal(store.save(mix,1,0,[[id,'param0',true]],'grid'),false);
  assert.equal(storage.writes,1);
});

test('A persisted parameter is an inert placeholder. Reject forged identities, fields and ambiguous instances',()=>{
  const mix=assigned(), storage=memory(), store=panelLayouts(storage);
  const rack=makePreset('sixband');
  assignRacks(mix,{'bus.A1':rack});
  const id=processorId(rack.nodes[3]);
  for (const field of ['gain','param3','param7','param-1','__proto__'])
    assert.equal(store.save(mix,1,0,[[id,field,true]],'list'),false);
  assert.ok(store.save(mix,1,0,[[id,'param1',false],mute],'list'));
  const data=JSON.parse(storage.raw), card=data.layouts[0].cards[0];
  for (const bad of [{id},{readOnly:false},{field:'mute'},{fx:{...card.fx,kind:'note'}},
    {fx:{...card.fx,node:'<img>'}},{fx:{...card.fx,scope:'in1'}},{fx:{...card.fx,values:[1]}}]) {
    data.layouts[0].cards[0]={...card,...bad};
    assert.deepEqual(ids(panelLayouts(memory(JSON.stringify(data))),mix),[]);
  }
  const reload=panelLayouts(storage);
  assert.ok(reload.save(mix,1,0,[[1,'mute',false],[0,'param1',true]],'grid'));
  assert.deepEqual(ids(reload,mix),['in1',null]);
  assert.ok(reload.save(mix,1,0,[[id,'param1',true]],'grid'));
  assert.deepEqual(ids(reload,mix),[id]);
  assignRacks(mix,{'bus.A1':rack,'in1:A1':rack});
  assert.deepEqual(ids(reload,mix),[null]);
});
