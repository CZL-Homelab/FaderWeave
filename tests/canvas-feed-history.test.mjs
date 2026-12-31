// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic regression for one shared FX tap across canvas history: undo,
// redo, source cuts, tap swaps and mute isolation on the legal 8x8 matrix.
// 共享抽头的跨路径历史回归：撤销、重做、删源、换口与静音串线防护。
// 纯合成数据，无设备、无计时、无浏览器；只走公开接口。
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { configure, limits, plan, studioMix } from '../packages/routes/studio.mjs';
import { hasSoloConflict, inputGate, trace } from '../packages/routes/mix.mjs';
import { assignRacks, createNode, detachMissingFeeds, editGraph, emptyGraph, makePreset,
  mixSnapshot, processorId, rackPlan, validateGraph, withRecorder } from '../packages/routes/workflow.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { canvasModel } from '../apps/studio/canvas-model.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';

const send='in2:A1', sibling='in2:B2', third='in2:B3', other='in5:A2';
const cable={scope:send,from:'n3'};
const edgeOf=(mix,id)=>mix.edges.find(edge=>edge.id===id);
// The compiled plan row for one send, or undefined while the rack is dry.
function opsFor(mix,id) {
  const edge=edgeOf(mix,id);
  if (!edge) return undefined;
  const i=mix.inputs.findIndex(item=>item.id===edge.sourceNode);
  const j=mix.buses.findIndex(item=>item.id===edge.destinationNode);
  return rackPlan(mix).find(([ri,rj])=>ri===i&&rj===j)?.[2];
}
function chainRack(kinds) {
  const graph=emptyGraph();
  graph.links=[];
  let prev='src';
  for (const kind of kinds) {
    const node=createNode(graph,kind,0,0);
    graph.nodes.push(node);
    graph.links.push({from:prev,to:node.id,port:0});
    prev=node.id;
  }
  graph.links.push({from:prev,to:'out',port:0});
  return graph;
}
function assignTargets(mix,inputId,busId,letter) {
  mix.inputs.find(item=>item.id===inputId).target='l:'+letter.repeat(64);
  mix.buses.find(item=>item.id===busId).target='o:'+letter.repeat(64);
}
// The same single-transaction harness the studio uses: one mix, one bounded
// undo stack, and graph edits tagged while independent controls stay plain.
function setup() {
  const mix=studioMix(8,8,false,'Potato');
  edgeOf(mix,send).enabled=true;
  assignRacks(mix,{[send]:makePreset('room')});
  const model={mix,positions:new Map()}, past=[], future=[], history=canvasHistory();
  const edits=canvasModel({model,recorder:{allowed:()=>true},apply(action){
    const before=mixSnapshot(model.mix);
    action();
    if (history.mark(before,model.mix)) past.push(before);
  }});
  return {model,past,future,change:edits.change,
    undo:(allowed=()=>true)=>history.travel(model,past,future,allowed),
    redo:()=>history.travel(model,future,past,()=>true)};
}

test('legal 8×8 matrix, layout guards and a bounded shared-tap plan / 合法8×8矩阵、布局边界与共享抽头的有界计划',()=>{
  assert.equal(limits.inputs,8);
  assert.equal(limits.outputs,8);
  const mix=studioMix(8,8,false,'Potato');
  assert.equal(mix.inputs.length,8);
  assert.equal(mix.buses.length,8);
  assert.equal(mix.edges.length,64);
  assert.equal(new Set(mix.edges.map(edge=>edge.id)).size,64);
  assert.deepEqual(mix.buses.map(bus=>bus.code),['A1','A2','A3','A4','A5','B1','B2','B3']);
  assert.deepEqual(studioMix(8,8).buses.map(bus=>bus.code),['A1','A2','A3','A4','A5','B1','B2','B3']);
  for (const [n,m,layout] of [[7,8,'Potato'],[8,7,'Potato'],[5,5,'Potato'],[8,8,'Banana'],
      [9,8,''],[8,9,''],[0,8,''],[8,0,''],[8,8,'Standard'],[8,8,'Nope'],[2.5,8,'']])
    assert.throws(()=>studioMix(n,m,false,layout),`studioMix(${n},${m},'${layout}') must be rejected`);
  assert.equal(studioMix(5,5,false,'Banana').edges.length,25);
  assert.equal(studioMix(3,2,false,'Standard').edges.length,6);
  // One tap on the full legal matrix keeps the compiled plan bounded.
  edgeOf(mix,send).enabled=true;
  edgeOf(mix,sibling).enabled=true;
  assignRacks(mix,{[send]:makePreset('room'),[sibling]:{...emptyGraph(),feed:cable}});
  const compiled=plan(mix);
  assert.equal(compiled.sends.length,64);
  assert.equal(compiled.processing.length,8);
  assert.ok(compiled.processing.every(row=>row.length===3));
  assert.equal(compiled.racks.length,2);
  assert.equal(compiled.racks.reduce((sum,row)=>sum+row[2].length,0),6);
  assert.ok(compiled.sends.flat().every(value=>Number.isFinite(value)&&value>=0));
  const level=10 ** (-12/20); // input -6 dB, send 0 dB, bus -6 dB
  assignTargets(mix,'in2','bus.A1','a');
  assignTargets(mix,'in2','bus.B2','b');
  const i2=mix.inputs.findIndex(item=>item.id==='in2');
  assert.deepEqual(plan(mix).sends[i2*8+0],[level,level]);
  assert.deepEqual(plan(mix).sends[i2*8+6],[level,level]);
  mix.inputs[1].mute=true;
  assert.deepEqual(plan(mix).sends[i2*8+0],[0,0]);
  assert.equal(inputGate(mix,mix.inputs[1]),'muted');
  assert.equal(trace(mix).find(path=>path.id===send).reason,'muted');
  mix.inputs[0].solo=true;
  // A solo may narrow a mix but can never reopen a local mute.
  assert.equal(inputGate(mix,mix.inputs[1]),'muted');
  assert.equal(hasSoloConflict({local:false,mute:true,solo:true}),true);
  assert.equal(hasSoloConflict({local:true,mute:true,solo:true}),false);
});

test('one tap enables its send once, keeps gain and repeats stay out of history / 抽头单次启用、保留增益且不重复入史',()=>{
  const s=setup();
  edgeOf(s.model.mix,sibling).gain=-6;
  assert.deepEqual(s.change('feed',[sibling],cable),[]);
  assert.equal(edgeOf(s.model.mix,sibling).enabled,true);
  assert.equal(edgeOf(s.model.mix,sibling).gain,-6);
  assert.deepEqual(s.model.mix.racks[sibling].feed,cable);
  assert.equal(s.past.length,1);
  // Repeating the identical tap is a visual no-op, never a second undo entry.
  assert.deepEqual(s.change('feed',[sibling],cable),[]);
  assert.equal(s.past.length,1);
  const frozen=JSON.stringify(s.model.mix);
  assert.equal(s.change('feed',[sibling],{scope:sibling,from:'n1'}),false);
  assert.equal(s.change('feed',['bus.A1'],cable),false);
  assert.equal(s.change('feed',['in2:Z9'],cable),false);
  assert.equal(s.change('delete',['a/n3']),false); // a shorthand key is not a scope
  assert.equal(JSON.stringify(s.model.mix),frozen);
  assert.equal(s.past.length,1);
});

test('tap swap rebases slots, relinks the sink and travels without touching the upstream rack / 换口重定基、改接末端并跨路径撤销',()=>{
  const s=setup();
  assert.ok(s.change('feed',[sibling],cable));
  assert.ok(s.change('preset',[sibling],{id:'parallel'}));
  const mixed=opsFor(s.model.mix,sibling);
  assert.deepEqual(mixed,[['highpass',0,0,150],['reverb',1,0,65,58,100],['mix',0,2,0,-15],
    ['highpass',3,0,110],['softclip',4,0,8],['mix',3,5,-3,-12]]);
  const upstream=opsFor(s.model.mix,send);
  const identities=s.model.mix.racks[send].nodes.map(node=>[node.id,processorId(node)]);
  // Moving the tap to the first card replaces the sink cable; the local cards
  // stay in the rack for rewiring and leave the compiled plan.
  assert.deepEqual(s.change('feed',[sibling],{scope:send,from:'n1'}),[]);
  const swapped=s.model.mix;
  assert.deepEqual(opsFor(swapped,sibling),[['highpass',0,0,150]]);
  assert.ok(swapped.racks[sibling].nodes.some(node=>node.id==='n3'));
  assert.deepEqual(opsFor(swapped,send),upstream); // the upstream rack is untouched
  assert.deepEqual(swapped.racks[send].nodes.map(node=>[node.id,processorId(node)]),identities);
  const frozen=JSON.stringify(s.model.mix);
  assert.equal(s.change('feed',[sibling],{scope:send,from:'n8'}),false); // no such tap
  assert.equal(s.change('feed',[send],{scope:sibling,from:'n3'}),false); // ring
  assert.equal(JSON.stringify(s.model.mix),frozen);
  assert.equal(s.undo(),'moved');
  const undone=s.model.mix;
  assert.deepEqual(opsFor(undone,sibling),mixed);
  assert.deepEqual(undone.racks[sibling].feed,cable);
  assert.equal(s.redo(),'moved');
  assert.deepEqual(opsFor(s.model.mix,sibling),[['highpass',0,0,150]]);
  // A swap entry does not own the send switch: a later manual disable survives
  // both directions and the restored rack stays gated as disconnected.
  edgeOf(s.model.mix,sibling).enabled=false;
  assert.equal(s.undo(),'moved');
  assert.deepEqual(s.model.mix.racks[sibling].feed,cable);
  assert.equal(edgeOf(s.model.mix,sibling).enabled,false);
  assert.equal(trace(s.model.mix).find(path=>path.id===sibling).reason,'disconnected');
  assert.equal(s.redo(),'moved');
  assert.deepEqual(s.model.mix.racks[sibling].feed,{scope:send,from:'n1'});
  assert.equal(edgeOf(s.model.mix,sibling).enabled,false);
});

test('deleting the tapped source closes every fed send and undo restores identity / 删除抽头源闭合全部受线发送并还原身份',()=>{
  const s=setup();
  assert.ok(s.change('feed',[sibling],cable));
  assert.ok(s.change('feed',[third],cable));
  const mixed=opsFor(s.model.mix,sibling);
  assert.deepEqual(opsFor(s.model.mix,third),mixed);
  const tapped=processorId(s.model.mix.racks[send].nodes.find(node=>node.id==='n3'));
  s.model.mix.inputs[4].gain=-31;
  s.model.mix.inputs[4].mute=true;
  assert.deepEqual(s.change('delete',[send+'/n3']),[]);
  const cut=s.model.mix;
  assert.equal(edgeOf(cut,send).rackClosed,true);
  assert.equal(edgeOf(cut,sibling).rackClosed,true);
  assert.equal(edgeOf(cut,third).rackClosed,true);
  assert.equal(cut.racks[sibling].feed,undefined);
  assert.equal(cut.racks[third].feed,undefined);
  assert.deepEqual(cut.racks[sibling].links,[]);
  assert.equal(s.undo(),'moved');
  const restored=s.model.mix;
  assert.equal(processorId(restored.racks[send].nodes.find(node=>node.id==='n3')),tapped);
  assert.deepEqual(restored.racks[sibling].feed,cable);
  assert.deepEqual(restored.racks[third].feed,cable);
  assert.equal(edgeOf(restored,send).rackClosed,undefined);
  assert.equal(edgeOf(restored,sibling).rackClosed,undefined);
  assert.equal(edgeOf(restored,third).rackClosed,undefined);
  assert.equal(restored.inputs[4].gain,-31); // independent controls survive
  assert.equal(restored.inputs[4].mute,true);
  assert.deepEqual(opsFor(restored,sibling),mixed);
  assert.equal(s.redo(),'moved');
  assert.equal(edgeOf(s.model.mix,sibling).rackClosed,true);
  assert.equal(edgeOf(s.model.mix,third).rackClosed,true);
  assert.equal(s.undo(),'moved');
  assert.equal(edgeOf(s.model.mix,sibling).rackClosed,undefined);
  // A card before the tap bridges on deletion; the shared feed stays attached.
  const t=setup();
  assert.ok(t.change('feed',[sibling],cable));
  assert.deepEqual(t.change('delete',[send+'/n1']),[]);
  const bridged=t.model.mix;
  assert.deepEqual(opsFor(bridged,sibling),[['reverb',0,0,65,58,100],['mix',0,1,0,-15]]);
  assert.deepEqual(bridged.racks[sibling].feed,cable);
  assert.equal(edgeOf(bridged,sibling).rackClosed,undefined);
  assert.equal(t.undo(),'moved');
  assert.equal(opsFor(t.model.mix,sibling).length,3);
  assert.equal(t.redo(),'moved');
  assert.equal(opsFor(t.model.mix,sibling).length,2);
});

test('an identical preset replacement cuts the feed and a recycled address never re-follows / 同名预设替换断线、回收地址不再追线',()=>{
  const s=setup();
  assert.ok(s.change('feed',[sibling],cable));
  const oldId=processorId(s.model.mix.racks[send].nodes.find(node=>node.id==='n3'));
  // The same recipe rebuilds every processor: the tap must not follow the lookalike.
  assert.deepEqual(s.change('preset',[send],{id:'room'}),[]);
  const replaced=s.model.mix;
  assert.equal(replaced.racks[sibling].feed,undefined);
  assert.deepEqual(replaced.racks[sibling].links,[]);
  assert.equal(edgeOf(replaced,sibling).rackClosed,true);
  assert.equal(edgeOf(replaced,send).rackClosed,undefined); // the new rack is a valid send
  assert.notEqual(processorId(replaced.racks[send].nodes.find(node=>node.id==='n3')),oldId);
  assert.equal(s.undo(),'moved');
  assert.equal(processorId(s.model.mix.racks[send].nodes.find(node=>node.id==='n3')),oldId);
  assert.deepEqual(s.model.mix.racks[sibling].feed,cable);
  assert.equal(edgeOf(s.model.mix,sibling).rackClosed,undefined);
  // Unit level: a freed id reused by a new card still cuts the fed send.
  const mix=studioMix(8,8,false,'Potato');
  const room=makePreset('room');
  const base={...mix,racks:{[send]:room,[sibling]:{...emptyGraph(),feed:cable}}};
  const cutRoom=editCanvas(room,'delete',['n3']);
  const fresh=createNode(cutRoom,'gain',300,200);
  assert.equal(fresh.id,'n3'); // createNode reuses the freed address
  cutRoom.nodes.push(fresh);
  cutRoom.links.push({from:'src',to:'n3',port:0},{from:'n3',to:'out',port:0});
  const detached=detachMissingFeeds(base,{[send]:cutRoom,[sibling]:{...emptyGraph(),feed:cable}});
  assert.equal(detached[sibling].feed,undefined);
  assert.deepEqual(detached[sibling].links,[]);
  assignRacks(mix,detached);
  assert.deepEqual(opsFor(mix,sibling),[['silence',0,0]]);
  assert.equal(edgeOf(mix,sibling).rackClosed,true);
  // The same instance through editGraph keeps its identity and the feed stays.
  const kept=detachMissingFeeds(base,{[send]:editGraph(room),[sibling]:{...emptyGraph(),feed:cable}});
  assert.deepEqual(kept[sibling].feed,cable);
});

test('mute closes the tapped path on both sends but never an unrelated rack / 静音闭合抽头双路而不串及无关路径',()=>{
  const s=setup();
  assert.ok(s.change('feed',[sibling],cable));
  edgeOf(s.model.mix,other).enabled=true;
  assert.ok(s.change('preset',[other],{id:'speech'}));
  assignTargets(s.model.mix,'in2','bus.A1','a');
  assignTargets(s.model.mix,'in2','bus.B2','b');
  assignTargets(s.model.mix,'in5','bus.A2','c');
  const level=10 ** (-12/20);
  const i2=s.model.mix.inputs.findIndex(item=>item.id==='in2');
  const i5=s.model.mix.inputs.findIndex(item=>item.id==='in5');
  assert.equal(trace(s.model.mix).find(path=>path.id===sibling).reason,'open');
  assert.deepEqual(plan(s.model.mix).sends[i2*8+6],[level,level]);
  assert.deepEqual(s.change('mute',[send+'/n3']),[]);
  const mutedMix=s.model.mix;
  assert.equal(edgeOf(mutedMix,send).rackClosed,true);
  assert.equal(edgeOf(mutedMix,sibling).rackClosed,true); // the tap carries the cut
  assert.equal(edgeOf(mutedMix,other).rackClosed,undefined); // another input never closes
  assert.deepEqual(opsFor(mutedMix,send),[['silence',0,0]]);
  assert.deepEqual(opsFor(mutedMix,sibling),[['silence',0,0]]);
  assert.equal(opsFor(mutedMix,other).length,4);
  const paths=trace(mutedMix);
  assert.equal(paths.find(path=>path.id===send).reason,'fxClosed');
  assert.equal(paths.find(path=>path.id===sibling).reason,'fxClosed');
  assert.equal(paths.find(path=>path.id===other).reason,'open');
  const compiled=plan(mutedMix);
  assert.deepEqual(compiled.sends[i2*8+0],[0,0]);
  assert.deepEqual(compiled.sends[i2*8+6],[0,0]);
  assert.deepEqual(compiled.sends[i5*8+1],[level,level]);
  assert.equal(s.undo(),'moved');
  assert.equal(edgeOf(s.model.mix,send).rackClosed,undefined);
  assert.equal(edgeOf(s.model.mix,sibling).rackClosed,undefined);
  assert.equal(s.redo(),'moved');
  assert.equal(edgeOf(s.model.mix,sibling).rackClosed,true);
  // A mute downstream of the tap closes only the fed send, never the upstream.
  const t=setup();
  assert.ok(t.change('feed',[sibling],cable));
  assert.deepEqual(t.change('add',[sibling+'/n1'],{kind:'gain'}),[sibling+'/n1']);
  assert.equal(opsFor(t.model.mix,sibling).length,4);
  assert.ok(t.change('mute',[sibling+'/n1']));
  const downstream=t.model.mix;
  assert.equal(edgeOf(downstream,sibling).rackClosed,true);
  assert.equal(edgeOf(downstream,send).rackClosed,undefined);
  assert.equal(opsFor(downstream,send).length,3);
  assert.equal(t.undo(),'moved');
  assert.equal(edgeOf(t.model.mix,sibling).rackClosed,undefined);
  assert.equal(edgeOf(t.model.mix,send).rackClosed,undefined);
  // The strip gate outranks a rack cut in the observer reasons.
  const u=setup();
  assert.ok(u.change('feed',[sibling],cable));
  assert.ok(u.change('mute',[send+'/n3']));
  assert.equal(edgeOf(u.model.mix,sibling).rackClosed,true);
  assignTargets(u.model.mix,'in2','bus.A1','a');
  u.model.mix.inputs[1].mute=true;
  assert.equal(trace(u.model.mix).find(path=>path.id===sibling).reason,'muted');
  assert.equal(inputGate(u.model.mix,u.model.mix.inputs[1]),'muted');
});

test('move-link rewires one destination while the sibling tap keeps its plan / 改线只重写本端、抽头计划保持不变',()=>{
  const s=setup();
  assert.ok(s.change('feed',[sibling],cable));
  const tapPlan=opsFor(s.model.mix,sibling);
  const own=opsFor(s.model.mix,send);
  // Move the tapped rack's output cable: its own send changes, the sibling tap
  // still reads the whole tapped card and is not rewritten.
  assert.deepEqual(s.change('move-link',[send+'/n2'],{oldTo:'out',oldPort:0,from:'n2',to:'out',port:0}),[]);
  const moved=s.model.mix;
  assert.deepEqual(opsFor(moved,send),[['highpass',0,0,150],['reverb',1,0,65,58,100]]);
  assert.deepEqual(opsFor(moved,sibling),tapPlan);
  // An occupied destination port fails atomically with the feed in place.
  const frozen=JSON.stringify(s.model.mix);
  const past=s.past.length;
  assert.equal(s.change('move-link',[send+'/n1'],{oldTo:'n3',oldPort:0,from:'src',to:'out',port:0}),false);
  assert.equal(JSON.stringify(s.model.mix),frozen);
  assert.equal(s.past.length,past);
  assert.equal(s.undo(),'moved');
  assert.deepEqual(opsFor(s.model.mix,send),own);
  assert.deepEqual(opsFor(s.model.mix,sibling),tapPlan);
});

test('feed chains honor the 16-slot tap budget and the 16-rack 8×8 budget / 抽头链16槽与8×8机架16层预算',()=>{
  const mix=studioMix(8,8,false,'Potato');
  const up=chainRack(['gain','pan','width','mono','swap','invert','highpass','lowpass','softclip','eq','lowshelf','highshelf']);
  const down=chainRack(['gain','pan','width','mono']);
  down.feed={scope:send,from:'n12'};
  assignRacks(mix,{[send]:up,[sibling]:down});
  const full=opsFor(mix,sibling);
  assert.equal(full.length,16); // the tap chain lands exactly on the slot budget
  assert.deepEqual(full[12],['gain',12,0,0]);
  assert.deepEqual(full[15],['mono',15,0]);
  const frozenRacks=structuredClone(mix.racks);
  const overflow=chainRack(['gain','pan','width','mono','gain']);
  overflow.feed={scope:send,from:'n12'};
  assert.throws(()=>assignRacks(mix,{[send]:up,[sibling]:overflow})); // a 17th slot
  assert.deepEqual(mix.racks,frozenRacks);
  // Two feed chains plus one dry rack fill the 16-rack budget of the 8×8 host.
  const chainMix=studioMix(8,8,false,'Potato');
  const first=['in1:A1','in1:A2','in1:A3','in1:A4','in1:A5','in1:B1','in1:B2','in1:B3'];
  const second=['in2:A1','in2:A2','in2:A3','in2:A4','in2:A5','in2:B1','in2:B2'];
  const racks={};
  first.forEach((id,index)=>{
    const graph=chainRack(['gain']);
    if (index>0) graph.feed={scope:first[index-1],from:'n1'};
    racks[id]=graph;
  });
  second.forEach((id,index)=>{
    const graph=chainRack(['gain']);
    if (index>0) graph.feed={scope:second[index-1],from:'n1'};
    racks[id]=graph;
  });
  racks['in3:A1']=makePreset('empty');
  assignRacks(chainMix,racks);
  assert.equal(Object.keys(chainMix.racks).length,16);
  const compiled=plan(chainMix);
  assert.equal(compiled.racks.length,15); // the dry rack compiles to no operations
  assert.equal(compiled.racks.reduce((sum,row)=>sum+row[2].length,0),64);
  assert.deepEqual(compiled.racks.find(row=>row[0]===0&&row[1]===7)[2].at(-1),['gain',7,0,0]);
  assert.deepEqual(compiled.racks.find(row=>row[0]===1&&row[1]===6)[2].at(-1),['gain',6,0,0]);
  assert.throws(()=>assignRacks(chainMix,{...racks,'in3:A2':chainRack(['gain'])})); // a 17th rack
  assert.equal(Object.keys(chainMix.racks).length,16);
  // Structural guards: a linear chain is legal, a ring, a self-feed, a cross
  // input, a missing tap, a bus rack, a note tap and an off-bus recorder are not.
  const guardMix=studioMix(8,8,false,'Potato');
  const gainRack=()=>chainRack(['gain']);
  assignRacks(guardMix,{
    [first[0]]:gainRack(),
    [first[1]]:Object.assign(gainRack(),{feed:{scope:first[0],from:'n1'}}),
    [first[2]]:Object.assign(gainRack(),{feed:{scope:first[1],from:'n1'}}),
  });
  assert.throws(()=>assignRacks(guardMix,{
    [first[0]]:Object.assign(gainRack(),{feed:{scope:first[2],from:'n1'}}),
    [first[1]]:Object.assign(gainRack(),{feed:{scope:first[0],from:'n1'}}),
    [first[2]]:Object.assign(gainRack(),{feed:{scope:first[1],from:'n1'}}),
  }));
  assert.throws(()=>assignRacks(guardMix,{[send]:Object.assign(gainRack(),{feed:{scope:send,from:'n1'}})}));
  assert.throws(()=>assignRacks(guardMix,{[sibling]:{...emptyGraph(),feed:{scope:'in1:A1',from:'n1'}}}));
  assert.throws(()=>assignRacks(guardMix,{[send]:makePreset('room'),[sibling]:{...emptyGraph(),feed:{scope:send,from:'n99'}}}));
  assert.throws(()=>assignRacks(guardMix,{'bus.A1':{...emptyGraph(),feed:{scope:send,from:'n1'}}}));
  const noteRack=emptyGraph();
  noteRack.nodes.push(createNode(noteRack,'note',0,0));
  assert.throws(()=>assignRacks(guardMix,{[send]:noteRack,[sibling]:{...emptyGraph(),feed:{scope:send,from:'n1'}}}));
  assert.throws(()=>assignRacks(guardMix,{[send]:makePreset('room'),[sibling]:withRecorder({...emptyGraph(),feed:cable})}));
});

test('feed fields fail strictly at both layers and gated undo keeps both stacks / 抽头字段双层严格校验与受阻撤销',()=>{
  const s=setup();
  const shape=feed=>{ const graph=emptyGraph(); graph.feed=feed; return graph; };
  for (const bad of [{scope:'x'.repeat(65),from:'n1'},{scope:5,from:'n1'},
      {scope:send,from:'src'},{scope:send,from:'n0'},{scope:send,from:'n01'},
      {scope:send,from:'n1x'},{scope:send,from:'n1000000'},{scope:send,from:'n1',extra:true},null,[]])
    assert.throws(()=>validateGraph(shape(bad)));
  // Shape alone is not ownership: the tapped node is only proven at plan time.
  assert.equal(validateGraph(shape({scope:send,from:'n99'})),true);
  assert.throws(()=>assignRacks(s.model.mix,{[send]:makePreset('room'),[sibling]:{...emptyGraph(),feed:{scope:send,from:'n99'}}}));
  // Recorders stay on buses: a tap send cannot carry one, a bus can.
  const frozen=JSON.stringify(s.model.mix);
  const past=s.past.length;
  assert.equal(s.change('record-tap',[send]),false);
  assert.equal(JSON.stringify(s.model.mix),frozen);
  assert.equal(s.past.length,past);
  assert.deepEqual(s.change('record-tap',['bus.A1']),[]);
  assert.ok(s.model.mix.racks['bus.A1'].nodes.some(node=>node.id==='rec'));
  // A refused travel leaves both histories and the live mix untouched.
  const t=setup();
  assert.ok(t.change('feed',[sibling],cable));
  const live=t.model.mix;
  assert.equal(t.undo(()=>false),'blocked');
  assert.equal(t.model.mix,live);
  assert.equal(t.past.length,1);
  assert.equal(t.future.length,0);
  assert.equal(t.undo(),'moved');
  assert.equal(t.model.mix.racks[sibling],undefined);
});

test('rebind and source cuts never restore dry audio on a fed send / 换绑与断源绝不恢复干声',()=>{
  const mix=studioMix(8,8,false,'Potato');
  edgeOf(mix,send).enabled=true;
  edgeOf(mix,sibling).enabled=true;
  assignRacks(mix,{[send]:makePreset('room'),[sibling]:{...emptyGraph(),feed:cable}});
  const tapped=processorId(mix.racks[send].nodes.find(node=>node.id==='n3'));
  const buses=structuredClone(mix.buses);
  buses[7].target='o:'+'c'.repeat(64); // an unrelated bus keeps the whole feed
  const next=configure(mix,mix.inputs,buses);
  assert.deepEqual(Object.keys(next.racks),[send,sibling]);
  assert.deepEqual(next.racks[sibling].feed,cable);
  assert.equal(edgeOf(next,sibling).enabled,true);
  assert.equal(edgeOf(next,sibling).rackClosed,undefined);
  assert.equal(processorId(next.racks[send].nodes.find(node=>node.id==='n3')),tapped);
  // Rebinding the shared input drops every rack and send on that strip.
  const mix2=studioMix(8,8,false,'Potato');
  edgeOf(mix2,send).enabled=true;
  assignRacks(mix2,{[send]:makePreset('room'),[sibling]:{...emptyGraph(),feed:cable}});
  mix2.inputs[1].target='l:'+'a'.repeat(64);
  const inputs=structuredClone(mix2.inputs);
  inputs[1].target='l:'+'b'.repeat(64);
  const rebound=configure(mix2,inputs,mix2.buses);
  assert.deepEqual(Object.keys(rebound.racks??{}),[]);
  assert.equal(edgeOf(rebound,send).enabled,false);
  assert.equal(edgeOf(rebound,sibling).enabled,false);
  // A bypassed fed send that loses its tap goes silent; it never reopens dry.
  const s=setup();
  assert.ok(s.change('feed',[sibling],cable));
  assert.deepEqual(s.change('chain',[sibling]),[]);
  const bypassed=s.model.mix;
  assert.equal(bypassed.racks[sibling].bypass,true);
  assert.equal(bypassed.racks[sibling].guardBypass,true);
  assert.equal(opsFor(bypassed,sibling).length,3); // the tap still carries the plan
  assert.deepEqual(s.change('delete',[send+'/n3']),[]);
  const closed=s.model.mix;
  assert.equal(edgeOf(closed,sibling).rackClosed,true);
  assert.deepEqual(opsFor(closed,sibling),[['silence',0,0]]);
  assert.equal(closed.racks[sibling].bypass,true); // state retained, not dropped
  assert.equal(closed.racks[sibling].guardBypass,true);
});
