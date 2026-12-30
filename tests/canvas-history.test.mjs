// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, emptyGraph, makePreset, mixSnapshot, processorId, withRecorder } from '../packages/routes/workflow.mjs';

const send='in2:A1', bus='bus.A2';
function session() {
  const history=canvasHistory(), past=[], future=[];
  const model={mix:studioMix(4,2,true)};
  function edit(change,graph=false) {
    const before=mixSnapshot(model.mix);
    change(model.mix);
    if (graph && !history.mark(before,model.mix)) return;
    past.push(before);
    if (past.length>40) past.shift();
    future.length=0;
  }
  function globalUndo(from=past,to=future) {
    history.transfer(from.at(-1),model.mix);
    to.push(model.mix);
    model.mix=from.pop();
  }
  return {
    model, past, future, edit, globalUndo,
    undo:(allowed=()=>true)=>history.travel(model,past,future,allowed),
    redo:(allowed=()=>true)=>history.travel(model,future,past,allowed),
    id:(scope=send)=>processorId(model.mix.racks?.[scope]?.nodes.find(n=>n.id==='n1')),
    put:(name,scope=send)=>edit(m=>assignRacks(m,{...m.racks,[scope]:makePreset(name)}),true)
  };
}

test('card geometry and graph undo share order but never rewind later mixer controls',()=>{
  const history=canvasHistory();
  const model={mix:studioMix(4,2,true)},past=[],future=[];
  const restored=[], layout={restore:rows=>restored.push(rows)};
  const entry=mixSnapshot(model.mix);
  history.markLayout(entry,layout,['initial'],['resized']);
  past.push(entry);
  const graph=mixSnapshot(model.mix);
  assignRacks(model.mix,{[send]:makePreset('voice')});
  assert.ok(history.mark(graph,model.mix));
  past.push(graph);
  past.push(mixSnapshot(model.mix));
  model.mix.inputs[1].mute=true;
  assert.equal(history.travelLayout(past,future,true),false);
  assert.equal(history.travel(model,past,future,()=>true),'moved');
  const current=model.mix;
  assert.equal(history.travelLayout(past,future,false),false);
  assert.equal(history.travelLayout(past,future,true),true);
  assert.equal(history.travelLayout(future,past,true),true);
  assert.deepEqual(restored,[['initial'],['resized']]);
  assert.equal(model.mix,current);
  assert.equal(model.mix.inputs[1].mute,true);
  assert.equal(history.travel(model,future,past,()=>true),'moved');
  assert.equal(model.mix.inputs[1].mute,true);
});

test('empty and exhausted canvas history leaves the microphone and controls alone',()=>{
  const s=session();
  s.edit(m=>{m.inputs[0].mute=true;});
  assert.equal(s.undo(),'none');
  s.put('voice');
  const first=s.id();
  s.edit(m=>{m.inputs[1].gain=-31;});
  s.put('broadcast');
  const second=s.id();
  s.edit(m=>{m.inputs[0].pan=28; m.edges[0].enabled=true;});
  s.edit(m=>assignRacks(m,{...m.racks,[bus]:makePreset('speech')}));
  const independent=s.id(bus);
  function check(id) {
    const {mix}=s.model;
    assert.equal(s.id(),id);
    assert.equal(s.id(bus),independent);
    assert.equal(mix.inputs[0].mute,true);
    assert.equal(mix.inputs[0].target,'probe0');
    assert.equal(mix.inputs[0].pan,28);
    assert.equal(mix.inputs[1].gain,-31);
    assert.equal(mix.edges[0].enabled,true);
  }
  assert.equal(s.undo(),'moved'); check(first);
  assert.equal(s.undo(),'moved'); check(undefined);
  assert.equal(s.undo(),'none'); check(undefined);
  assert.equal(s.redo(),'moved'); check(first);
  assert.equal(s.redo(),'moved'); check(second);
  assert.equal(s.redo(),'none'); check(second);
});

test('global undo and canvas undo can interleave without reviving a removed graph',()=>{
  const s=session();
  s.put('voice');
  const initial=s.id();
  s.edit(m=>{m.inputs[0].mute=true;});
  s.edit(m=>{m.inputs[1].gain=-31;});
  assert.equal(s.undo(),'moved');
  s.globalUndo();
  assert.equal(s.model.mix.inputs[1].gain,-3);
  assert.equal(s.model.mix.inputs[0].mute,true);
  assert.equal(s.model.mix.racks,undefined);
  assert.equal(s.redo(),'moved');
  assert.equal(s.id(),initial);
  assert.equal(s.model.mix.inputs[1].gain,-3);
  s.globalUndo(s.future,s.past);
  assert.equal(s.model.mix.inputs[1].gain,-31);
  assert.equal(s.id(),initial);
  s.globalUndo();
  s.globalUndo();
  assert.equal(s.redo(),'moved');
  assert.equal(s.id(),initial);
  assert.equal(s.model.mix.inputs[0].mute,true);
});

test('same preset replacement keeps distinct identities and follows history lifetime',()=>{
  const s=session();
  s.put('voice');
  const a=s.id();
  s.put('voice');
  const b=s.id();
  assert.notEqual(a,b);
  assert.equal(s.undo(),'moved');
  assert.equal(s.id(),a);
  assert.equal(s.redo(),'moved');
  assert.equal(s.id(),b);
  for (let i=0;i<40;i++) s.edit(m=>{m.inputs[1].gain=-i;});
  assert.equal(s.undo(),'none');
  s.put('broadcast');
  s.past.length=s.future.length=0; // Device rebind.
  assert.equal(s.undo(),'none');
  assert.equal(s.redo(),'none');
});

test('multi-rack undo checks the active recorder, gates and conflicting edits atomically',()=>{
  const s=session();
  const closed=emptyGraph();
  closed.links=[];
  s.edit(m=>assignRacks(m,{[bus]:withRecorder(emptyGraph()),[send]:closed}),true);
  const gate=()=>s.model.mix.edges.find(e=>e.id===send).rackClosed;
  s.edit(m=>{m.inputs[0].mute=true;});
  assert.equal(gate(),true);
  const previous=s.model.mix, history=s.past.slice();
  assert.equal(s.undo(candidate=>candidate.racks?.[bus]?.nodes.some(n=>n.id==='rec')),'blocked');
  assert.equal(s.model.mix,previous);
  assert.deepEqual(s.past,history);
  assert.equal(s.future.length,0);
  assert.equal(s.undo(),'moved');
  assert.equal(gate(),undefined);
  assert.equal(s.redo(),'moved');
  assert.equal(gate(),true);
  s.edit(m=>assignRacks(m,{...m.racks,[send]:makePreset('speech')}));
  const latest=s.id();
  assert.equal(s.undo(),'blocked');
  assert.equal(s.id(),latest);
  assert.equal(s.model.mix.inputs[0].mute,true);
});

test('restoring a ninth delay cannot partially rewrite mixer history',()=>{
  const s=session();
  const racks=Object.fromEntries(s.model.mix.edges.map(e=>[e.id,makePreset('echo')]));
  assignRacks(s.model.mix,racks);
  s.put('voice');
  s.edit(m=>assignRacks(m,{...m.racks,[bus]:makePreset('echo')}));
  const before=JSON.stringify(s.model);
  assert.equal(s.undo(),'blocked');
  assert.equal(JSON.stringify(s.model),before);
  assert.equal(s.past.length,2);
  assert.equal(s.future.length,0);
});
