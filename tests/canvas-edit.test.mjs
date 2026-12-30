// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { assignRacks, bypassBlocked, canvasId, catalog, compileGraph, editGraph, emptyGraph, makePreset, mixSnapshot,
  processorId, validateGraph, withRecorder } from '../packages/routes/workflow.mjs';
import { loadScene, saveScene, studioMix } from '../packages/routes/studio.mjs';

const add=(g,kind,args={})=>editCanvas(g,'add',[],{kind,...args});
const node=(g,id)=>g.nodes.find(n=>n.id===id);
const from=(g,to,port=0)=>g.links.find(l=>l.to===to && l.port===port)?.from;
const silence=[['silence',0,0]];

test('new dry comparisons honor cuts, while an unfinished legacy comparison survives recall and undo',()=>{
  const legacy={...emptyGraph(),links:[],bypass:true};
  const mix=studioMix();
  assignRacks(mix,{'bus.A1':legacy});
  const old=mixSnapshot(mix);
  const recalled=loadScene(saveScene(mix,'Old comparison')).racks['bus.A1'];
  assert.deepEqual(recalled,legacy);
  assert.deepEqual(compileGraph(recalled),[]);
  const source=editCanvas(add(emptyGraph(),'gain'),'mute',['n1']);
  const island=editCanvas(recalled,'paste',[],{source,ids:['n1']});
  assert.deepEqual(compileGraph(island),[]);
  assert.deepEqual(compileGraph(editCanvas(island,'delete',['n1'])),[]);
  const dry=editCanvas(editCanvas(recalled,'chain'),'chain');
  assert.ok(dry.bypass && dry.guardBypass && bypassBlocked(dry));
  assert.deepEqual(compileGraph(dry),silence);
  assignRacks(mix,{'bus.A1':dry});
  assert.ok(loadScene(saveScene(mix,'New comparison')).buses[0].rackClosed);
  assert.ok(!old.buses[0].rackClosed);
  assert.deepEqual(compileGraph(old.racks['bus.A1']),[]);
  assert.deepEqual(compileGraph(editCanvas(dry,'link',[],{from:'src',to:'out'})),[]);
  assert.throws(()=>validateGraph({...dry,guardBypass:1}));
});

test('a bypassed rack only goes dry if some branch can still reach the output',()=>{
  const legacy=makePreset('voice');
  legacy.bypass=true;
  node(legacy,'n1').muted=true;
  assert.ok(bypassBlocked(legacy));
  node(legacy,'n1').muted=false;
  assert.deepEqual(compileGraph(legacy),[]);
  assert.deepEqual(compileGraph(editCanvas(legacy,'unlink',[],{to:'n2'})),silence);
  const split=editCanvas(add(emptyGraph(),'reverb'),'parallel',['n1']);
  const dry=editCanvas(split,'chain');
  assert.deepEqual(compileGraph(editCanvas(dry,'mute',['n1'])),[]);
  const wet=editCanvas(dry,'unlink',[],{to:'n2',port:0});
  assert.deepEqual(compileGraph(wet),[]);
  assert.ok(bypassBlocked(editCanvas(wet,'bypass',['n2'])));
  assert.ok(bypassBlocked(editCanvas(wet,'mute',['n1'])));
  assert.ok(bypassBlocked(editCanvas(dry,'delete',['n2'])));
  assert.ok(bypassBlocked(editCanvas(dry,'unlink',[],{to:'out'})));
  assert.deepEqual(compileGraph(dry),[]);
});

test('canvas groups distinguish effects without parameters across edits, snapshots and reuse',()=>{
  const g=withRecorder(['mono','mono','swap','invert','gain','note'].reduce((graph,k)=>add(graph,k),emptyGraph()));
  const copy=editGraph(g);
  const ids=['n1','n2','n3','n4','n5'];
  const identities=graph=>ids.map(id=>canvasId(node(graph,id)));
  const expected=identities(g);
  assert.ok(expected.every(id=>typeof id==='string' && id.length));
  assert.equal(new Set(expected).size,ids.length);
  assert.deepEqual(identities(copy),expected);
  for (const id of ['src','out','rec','n6']) assert.equal(canvasId(node(g,id)),undefined);
  for (const id of ids.slice(0,4)) assert.equal(processorId(node(g,id)),undefined);
  const mix=studioMix();
  assignRacks(mix,{'bus.A1':g});
  assert.deepEqual(identities(mixSnapshot(mix).racks['bus.A1']),expected);
  const recalled=loadScene(saveScene(mix,'Group')).racks['bus.A1'];
  assert.ok(identities(recalled).every(id=>!expected.includes(id)));
  const muted=editCanvas(copy,'mute',ids);
  assert.deepEqual(identities(muted),expected);
  const replacement=add(editCanvas(muted,'delete',['n1']),'mono');
  assert.notEqual(canvasId(node(replacement,'n1')),expected[0]);
  const pasted=editCanvas(emptyGraph(),'paste',[],{source:g,ids});
  assert.ok(identities(pasted).every(id=>!expected.includes(id)));
});

test('canvas mute closes every effect even while bypassed and survives scene recall',()=>{
  for (const kind of Object.keys(catalog).filter(k=>k!=='note')) {
    const g=add(emptyGraph(),kind);
    const bypassed=editCanvas(g,'bypass',['n1']);
    assert.deepEqual(compileGraph(bypassed),[]);
    const muted=editCanvas(bypassed,'mute',['n1']);
    assert.deepEqual(compileGraph(muted),silence);
    assert.deepEqual(compileGraph(editCanvas(muted,'enable',['n1'])),silence);
    assert.deepEqual(compileGraph(editCanvas(muted,'unmute',['n1'])),[]);
    assert.deepEqual(compileGraph(g)[0][0],kind);
    const mix=studioMix();
    assignRacks(mix,{'in1:A1':muted,'bus.A2':editCanvas(g,'unmute',['n1'])});
    const saved=saveScene(mix,'Canvas');
    const loaded=loadScene(JSON.parse(JSON.stringify(saved)));
    assert.deepEqual(loaded.racks,mix.racks);
    assert.ok(loaded.edges[0].rackClosed);
    assert.ok(!loaded.buses[1].rackClosed);
  }
});

test('muting a shared feed and muting one wet branch have distinct results',()=>{
  const g=add(add(emptyGraph(),'gain'),'delay');
  const split=editCanvas(g,'parallel',['n2']);
  assert.deepEqual(compileGraph(split),[['gain',0,0,0],['delay',1,0,260,28,22],['mix',1,2,-6,-6]]);
  assert.deepEqual(compileGraph(editCanvas(split,'mute',['n1'])),silence);
  assert.deepEqual(compileGraph(editCanvas(split,'mute',['n2'])),[['gain',0,0,0],['mix',1,0,-6,-60]]);
  const pair=['n1','n2'];
  const restored=editCanvas(editCanvas(editCanvas(editCanvas(split,'mute',pair),
    'bypass',pair),'unmute',pair),'enable',pair);
  assert.deepEqual(compileGraph(restored),compileGraph(split));
  for (const id of pair) assert.equal(processorId(node(restored,id)),processorId(node(g,id)));
});

test('serial inserts, specific input ports and disconnections preserve other branches and the recorder',()=>{
  const original=withRecorder(makePreset('parallel'));
  const before=structuredClone(original);
  const g=add(original,'pan',{to:'n3',port:1,x:25,y:76});
  assert.equal(from(g,'n4'),'n2');
  assert.equal(from(g,'n3',1),'n4');
  assert.equal(from(g,'n3'),'src');
  assert.deepEqual([node(g,'n4').x,node(g,'n4').y],[25,76]);
  const split=add(g,'gate',{after:'src'});
  assert.equal(from(split,'n1'),'n5');
  assert.equal(from(split,'n3'),'n5');
  const dry=add(split,'eq',{after:'n5',to:'n3'});
  assert.equal(from(dry,'n3'),'n6');
  assert.equal(from(dry,'n1'),'n5');
  const loose=editCanvas(dry,'unlink',[],{to:'n3',port:1});
  assert.equal(from(loose,'n3',1),undefined);
  const plugged=editCanvas(loose,'link',[],{from:'src',to:'n3',port:1});
  assert.equal(from(plugged,'n3',1),'src');
  assert.equal(from(plugged,'rec'),'out');
  const off=editCanvas(plugged,'unlink',[],{to:'out'});
  assert.deepEqual(compileGraph(add(off,'gain')),silence);
  assert.deepEqual(original,before);
});

test('delete bridges consecutive single wires in either order and leaves ambiguous junctions open',()=>{
  const g=makePreset('voice');
  for (const ids of [['n1','n2'],['n2','n1']]) {
    const result=editCanvas(g,'delete',ids);
    assert.equal(from(result,'n3'),'src');
    assert.deepEqual(compileGraph(result),[['gain',0,0,-2]]);
    assert.equal(processorId(node(result,'n3')),processorId(node(g,'n3')));
  }
  const split=makePreset('parallel');
  assert.deepEqual(compileGraph(editCanvas(split,'delete',['n3'])),silence);
  assert.equal(from(editCanvas(split,'delete',['n2']),'n3',1),'n1');
});

test('paste keeps annotations and internal links, isolates audio by default and renews every processor',()=>{
  const source=add(makePreset('voice'),'note');
  node(source,'n4').text='Memo';
  const original=structuredClone(source);
  const ids=['n2','n1','n4'];
  const result=editCanvas(source,'paste',[],{source,ids});
  assert.deepEqual(compileGraph(result),compileGraph(source));
  assert.equal(from(result,'n5'),'n6');
  assert.equal(from(result,'n6'),undefined);
  assert.equal(node(result,'n7').text,'Memo');
  assert.notEqual(processorId(node(result,'n5')),processorId(node(source,'n2')));
  assert.equal(processorId(node(result,'n2')),processorId(node(source,'n2')));
  node(result,'n5').values[0]=8000;
  assert.deepEqual(source,original);
  const g=add(emptyGraph(),'pan');
  const attached=editCanvas(g,'paste',[],{source,ids,after:'n1'});
  assert.deepEqual(compileGraph(attached),[['pan',0,0,0],['highpass',1,0,85],['lowpass',2,0,16500]]);
  assert.throws(()=>editCanvas(g,'paste',[],{source,ids:['n1','n3'],after:'n1'}));
});

test('invalid edits, cycles and malformed mute flags are rejected atomically',()=>{
  const g=withRecorder(add(makePreset('voice'),'note'));
  const before=structuredClone(g);
  for (const id of ['src','out','rec','n4','missing']) {
    assert.throws(()=>editCanvas(g,'mute',['n1',id]));
    if (id==='missing') continue;
    const bad=structuredClone(g);
    node(bad,id).muted=false;
    assert.throws(()=>validateGraph(bad));
  }
  for (const bad of [null,1,'false',undefined]) {
    const copy=structuredClone(g);
    node(copy,'n1').muted=bad;
    assert.throws(()=>validateGraph(copy));
  }
  assert.throws(()=>editCanvas(g,'link',[],{from:'n3',to:'n1'}),/Cycle/);
  assert.throws(()=>editCanvas(g,'link',[],{from:'n1',to:'out',port:1}));
  assert.throws(()=>editCanvas(g,'unlink',[],{to:'rec'}));
  assert.throws(()=>editCanvas(g,'delete',['src']));
  assert.throws(()=>editCanvas(g,'paste',[],{source:g,ids:['rec']}));
  assert.throws(()=>add(g,'foreign'));
  assert.throws(()=>add(g,'gain',{after:'n1',to:'out'}));
  assert.throws(()=>add(g,'gain',{x:8193}));
  assert.deepEqual(g,before);
  let full=g;
  for (let i=3;i<16;i++) full=add(full,'gain');
  assert.throws(()=>add(full,'gain'));
  assert.throws(()=>editCanvas(full,'parallel',['n1']));
});
