// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { configure, loadScene, saveScene, studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, emptyGraph, makePreset, mixSnapshot, rackPlan } from '../packages/routes/workflow.mjs';
import { canvasModel } from '../apps/studio/canvas-model.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';

const a='in2:B1', b='in2:B2', c='in2:B3';
const cable={scope:a,from:'n3'};
const ops=(mix,bus)=>rackPlan(mix).find(([i,j])=>i===1 && mix.buses[j].code===bus)?.[2];
const edge=(mix,key)=>mix.edges.find(e=>e.id===key);
function setup() {
  const mix=studioMix(8,8,false,'Potato');
  edge(mix,a).enabled=true;
  edge(mix,b).gain=-6;
  assignRacks(mix,{[a]:makePreset('room')});
  const model={mix,positions:new Map()}, past=[], future=[], history=canvasHistory();
  const edits=canvasModel({model,recorder:{allowed:()=>true},apply(action) {
    const before=mixSnapshot(model.mix);
    action();
    if (history.mark(before,model.mix)) past.push(before);
  }});
  return {model,mix,change:edits.change,undo:()=>history.travel(model,past,future,()=>true),
    redo:()=>history.travel(model,future,past,()=>true)};
}
test('one FX output replaces the existing dry send, shared edits and cuts reach both buses',()=>{
  const {mix,change}=setup();
  edge(mix,b).enabled=true;
  mix.buses[6].mute=true;
  assert.deepEqual(change('feed',[b],cable),[]);
  assert.equal(edge(mix,b).gain,-6);
  assert.equal(mix.buses[6].mute,true);
  assert.deepEqual(ops(mix,'B2'),ops(mix,'B1'));
  assert.equal(rackPlan(mix).length,2);
  assert.ok(change('change',[a+'/n2'],{index:0,value:42}));
  assert.equal(ops(mix,'B2')[1][3],42);
  edge(mix,a).enabled=false;
  assert.deepEqual(ops(mix,'B2'),ops(mix,'B1'));
  assert.ok(change('mute',[a+'/n3']));
  assert.equal(edge(mix,b).rackClosed,true);
  assert.ok(change('unmute',[a+'/n3']));
  assert.equal(edge(mix,b).rackClosed,undefined);
  assert.ok(change('direct',[b]));
  assert.equal(mix.racks[b],undefined);
  assert.ok(ops(mix,'B1'));
});
test('branch and send enable share one undo, independent later mute survives',()=>{
  const {model,change,undo,redo}=setup();
  assert.ok(change('feed',[b],cable));
  model.mix.inputs[1].mute=true;
  assert.equal(undo(),'moved');
  assert.equal(edge(model.mix,b).enabled,false);
  assert.equal(model.mix.racks[b],undefined);
  assert.equal(model.mix.inputs[1].mute,true);
  assert.equal(redo(),'moved');
  assert.equal(edge(model.mix,b).enabled,true);
  assert.deepEqual(model.mix.racks[b].feed,cable);
  edge(model.mix,b).enabled=false;
  assert.equal(undo(),'blocked');
});
test('upstream taps stop at their selected card and rebase downstream slots, including nested splits',()=>{
  const {mix,change}=setup();
  assert.ok(change('feed',[b],{scope:a,from:'n1'}));
  assert.equal(ops(mix,'B2').length,1);
  assert.ok(change('preset',[b],{id:'parallel'}));
  assert.deepEqual(ops(mix,'B2').map(row=>row.slice(0,3)),[
    ['highpass',0,0],['highpass',1,0],['softclip',2,0],['mix',1,3]]);
  assert.ok(change('feed',[c],{scope:b,from:'n3'}));
  assert.deepEqual(ops(mix,'B3'),ops(mix,'B2'));
  const before=mixSnapshot(mix);
  assert.equal(change('feed',[a],{scope:b,from:'n3'}),false);
  assert.deepEqual(mix,before);
  assert.ok(change('delete',[a+'/n1']));
  assert.equal(edge(mix,b).rackClosed,true);
  assert.equal(edge(mix,c).rackClosed,true);
});
test('scenes validate tap ownership and endpoints, rebind cuts a lost feed without restoring dry audio',()=>{
  const {mix,change}=setup();
  mix.buses[5].target='o:'+'a'.repeat(64);
  assert.ok(change('feed',[b],cable));
  const saved=saveScene(mix,'Synthetic branch');
  assert.equal(change('feed',[b],{scope:a,from:'n8'}),false);
  assert.equal(change('feed',[b],{scope:'in1:B2',from:'n1'}),false);
  assert.deepEqual(saveScene(mix,'Synthetic branch'),saved);
  assert.deepEqual(rackPlan(loadScene(saved)),rackPlan(mix));
  for (const feed of [{scope:'in1:B1',from:'n1'}, {...cable,from:'src'}, {...cable,from:'n9'}, {...cable,extra:true}]) {
    assert.throws(()=>assignRacks(mix,{...mix.racks,'in1:B1':makePreset('room'),[b]:{...emptyGraph(),feed}}));
  }
  const buses=structuredClone(mix.buses);
  buses[5].target='o:'+'b'.repeat(64);
  const next=configure(mix,mix.inputs,buses);
  assert.equal(next.racks[a],undefined);
  assert.equal(edge(next,b).rackClosed,true);
  assert.deepEqual(next.racks[b].links,[]);
  assert.ok(change('preset',[a],{id:'room'}));
  assert.equal(edge(mix,b).rackClosed,true);
});
