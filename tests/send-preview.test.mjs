// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { interviewMix } from '../apps/studio/interview.mjs';
import { listenerRoutes } from '../apps/studio/listener-routes.mjs';
import { sendPreview } from '../apps/studio/send-preview.mjs';
import { trace } from '../packages/routes/mix.mjs';
import { plan, studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, emptyGraph, makePreset } from '../packages/routes/workflow.mjs';

function expected(mix,inputId) {
  const {sends}=plan(mix);
  return trace(mix).flatMap(({sourceNode,enabled,reason},k)=>
    sourceNode===inputId ? [{enabled,reason,levels:sends[k]}] : []);
}

test('8×8 compares a single input in output order, including floors, hard pan and both FX gates',()=>{
  const mix=studioMix(8,8,true,'Potato');
  for (const slot of [...mix.inputs,...mix.buses]) slot.alias='Same';
  Object.assign(mix.inputs[7],{pan:100,gain:-40});
  mix.buses[0].mute=true;
  mix.buses[1].gain=-60;
  mix.edges[59].gain=-60;
  mix.edges[63].gain=-30;
  const cut={...emptyGraph(),links:[]};
  assignRacks(mix,{'in8:B1':cut,'bus.B2':cut,'in8:B3':makePreset('room')});
  const saved=structuredClone(mix), rack=mix.racks['in8:B3'];
  const flips=new Set(mix.buses.map(bus=>bus.id).reverse());
  const copy=structuredClone(mix);
  for (const edge of copy.edges) if (edge.sourceNode==='in8') edge.enabled=!edge.enabled;
  const before=expected(mix,'in8'), after=expected(copy,'in8');
  const result=sendPreview(mix,'in8',flips);
  assert.deepEqual(result,{trial:false,rows:mix.buses.map(({id},j)=>({
    id,before:before[j],after:after[j],isolation:'listenerUnknown'
  }))});
  assert.equal(before[0].reason,'busMuted');
  assert.deepEqual(after.map(s=>s.reason),['disconnected','busOff','open','sendOff','open','fxClosed','fxClosed','open']);
  assert.deepEqual(after[7].levels,[0,10**(-76/20)]);
  assert.deepEqual(mix,saved);
  assert.equal(mix.racks['in8:B3'],rack);
  assert.equal(flips.size,8);
});

test('previewing eight outputs reads the graph only as often as one full plan',()=>{
  const mix=studioMix(1,8,true), graph=makePreset('room');
  let reads=0;
  mix.racks={get 'bus.A1'() { reads++; return graph; }};
  plan(mix);
  const baseline=reads;
  reads=0;
  assert.equal(sendPreview(mix,'in1',new Set(['bus.A1','bus.B3'])).rows.length,8);
  assert.ok(baseline>0);
  assert.equal(reads,baseline);
});

test('the default is read-only and a proposed connection cannot bypass mute, solo or assignment',()=>{
  const mix=studioMix(2,1,true), flip=new Set(['bus.A1']);
  const [row]=sendPreview(mix,'in1').rows;
  assert.deepEqual(row.before,{enabled:false,reason:'disconnected',levels:[0,0]});
  assert.deepEqual(row.after,row.before);
  const blocked=(mix,reason)=>assert.deepEqual(sendPreview(mix,'in1',flip).rows[0].after,
    {enabled:true,reason,levels:[0,0]});
  mix.inputs[0].mute=mix.inputs[0].solo=true;
  blocked(mix,'muted');
  mix.inputs[0].mute=mix.inputs[0].solo=false;
  mix.inputs[1].solo=true;
  blocked(mix,'otherSolo');
  mix.inputs[1].solo=false;
  mix.inputs[0].gain=-60;
  blocked(mix,'faderOff');
  blocked(studioMix(1,1),'unassigned');
});

test('Standard uses A1 and B1, even with duplicate names and a pending destination',()=>{
  const mix=studioMix(3,2,false,'Standard');
  for (const slot of [...mix.inputs,...mix.buses]) slot.alias=slot.src='Same';
  mix.inputs[0].target='a:42:3';
  mix.inputs[1].target='l:'+'a'.repeat(64);
  mix.buses[0].target='o:'+'b'.repeat(64);
  mix.buses[1].pending=true;
  mix.edges[1].enabled=true;
  const unread=()=>{throw Error('Private field read');};
  Object.defineProperty(mix,'macros',{enumerable:true,get:unread});
  Object.defineProperty(mix.inputs[0],'src',{get:unread});
  Object.defineProperty(mix.edges[0],'privateLabel',{enumerable:true,get:unread});
  const result=sendPreview(mix,'in1',new Set(['bus.A1']));
  assert.equal(result.trial,false);
  assert.deepEqual(result.rows.map(r=>[r.id,r.after.reason,r.isolation]),[
    ['bus.A1','open','listenerWhole'],['bus.B1','unassigned','listenerWhole']
  ]);
  assert.deepEqual(result.rows[1].after,result.rows[1].before);
  assert.equal(sendPreview(mix,'in2').rows[0].isolation,'listenerWhole');
  assert.doesNotMatch(JSON.stringify(result),/Same|a:42:3|[ab]{64}/);
});

test('only Interview reports isolation, separately from a forced-open guest or OBS return',()=>{
  const mix=interviewMix(), saved=structuredClone(mix);
  for (const [i,j,key] of [[1,2,'listenerSelf'],[2,3,'listenerSelf'],[3,2,'listenerReturn']]) {
    const {trial,rows}=sendPreview(mix,mix.inputs[i].id,new Set([mix.buses[j].id]));
    assert.equal(trial,true);
    assert.equal(rows[j].before.reason,'disconnected');
    assert.equal(rows[j].after.reason,'open');
    assert.equal(rows[j].isolation,key);
    for (const row of rows) assert.equal(row.isolation,listenerRoutes(mix,row.id).rows[i].isolation);
  }
  assert.deepEqual(mix,saved);
  delete mix.rehearsal;
  const plain=sendPreview(mix,'in2');
  assert.equal(plain.trial,false);
  assert.ok(plain.rows.every(row=>row.isolation==='listenerUnknown'));
});

test('reject unknown selections, forged slots, reordered cells and invalid or stale racks as a unit',()=>{
  const mix=studioMix(2,2,true);
  assert.equal(sendPreview(null,'in1'),null);
  assert.equal(sendPreview({},'in1'),null);
  for (const id of ['in3','bus.A1','Same',1,null]) assert.equal(sendPreview(mix,id),null);
  for (const flips of [null,[],{},new Set(['A1']),new Set(['bus.A1','bus.A3']),new Set([mix.buses[0]])])
    assert.equal(sendPreview(mix,'in1',flips),null);
  for (const change of [
    m=>m.inputs.reverse(),m=>m.edges.reverse(),m=>m.edges.pop(),m=>{delete m.edges[1];},
    m=>{m.inputs.length=9;},m=>{m.buses.length=9;},m=>{m.inputs[1].pan=NaN;},
    m=>{m.edges[2].gain=13;},m=>{m.edges[3].enabled=1;},m=>{m.buses[1].mute='false';},
    m=>{m.inputs[1].local=false;},m=>{m.edges[3].sourceNode='in1';},
    m=>{m.buses[1].kind='input';},m=>{m.buses[1].id='bus.A1';},
    m=>{m.edges[0].rackClosed=true;},m=>{m.racks={'in1:A1':{...emptyGraph(),links:[]}};},
    m=>{m.racks={'in1:A1':{...emptyGraph(),feed:{scope:'in2:A1',from:'n1'}},'in2:A1':makePreset('room')};}
  ]) {
    const bad=structuredClone(mix);
    change(bad);
    assert.equal(sendPreview(bad,'in2'),null,String(change));
  }
  const swapped=studioMix(1,2);
  swapped.buses.reverse();
  swapped.edges.reverse();
  assert.equal(sendPreview(swapped,'in1'),null);
  for (const change of [m=>{m.inputs[1].target='probe0';},m=>{m.shared=[];},m=>{m.probe=false;}]) {
    const bad=interviewMix();
    change(bad);
    assert.equal(sendPreview(bad,'in1'),null);
  }
});

test('a tapped send has its own switch but still follows an upstream node mute',()=>{
  const mix=studioMix(1,2,true);
  mix.edges.forEach(edge=>{edge.enabled=true;});
  assignRacks(mix,{
    'in1:A1':makePreset('voice'),
    'in1:A2':{...emptyGraph(),feed:{scope:'in1:A1',from:'n3'}}
  });
  const saved=structuredClone(mix), flips=new Set(['bus.A1']);
  const {rows}=sendPreview(mix,'in1',flips);
  assert.deepEqual(rows.map(r=>[r.before.reason,r.after.reason]),[
    ['open','disconnected'],['open','open']
  ]);
  assert.deepEqual(rows[1].after,rows[1].before);
  assert.ok(rows[1].after.levels.every(value=>value>0));
  assert.deepEqual(mix,saved);

  const closed=structuredClone(mix);
  closed.racks['in1:A1'].nodes.find(n=>n.id==='n3').muted=true;
  assignRacks(closed,closed.racks);
  assert.deepEqual(plan(closed).sends,[[0,0],[0,0]]);
  assert.deepEqual(sendPreview(closed,'in1',flips).rows.map(r=>r.after.reason),['disconnected','fxClosed']);
});
