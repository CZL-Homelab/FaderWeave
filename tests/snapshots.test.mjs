// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { studioMix, plan } from '../packages/routes/studio.mjs';
import { captureLevels, compareLevels, putLevels, readLevels, temporary } from '../packages/routes/snapshots.mjs';

const state={run:4,phase:'running'};
const scene=()=>{
  const mix=studioMix(2,2);
  mix.inputs.forEach((item,i)=>item.target='i:'+String(i).repeat(64));
  mix.buses.forEach((item,i)=>item.target='o:'+String(i+2).repeat(64));
  for (const edge of mix.edges) edge.enabled=true;
  return mix;
};
test('Partial recall and undo change only the selected headphone send across concurrent mute',()=>{
  const mix=scene();
  const snapshot=captureLevels(mix,state,'Meeting',['in2:A1','bus.A2','in1']);
  assert.deepEqual(readLevels(JSON.stringify([snapshot])),[snapshot]);
  mix.edges[2].gain=-15;
  mix.buses[1].gain=-2;
  const [send]=compareLevels(mix,state,snapshot.rows);
  mix.inputs[0].mute=true;
  mix.inputs[1].highPass=true;
  const before=structuredClone(mix);
  const undo=putLevels(mix,state,[send]);
  assert.equal(mix.edges[2].gain,0);
  assert.deepEqual(plan(mix).sends[3],plan(before).sends[3]);
  assert.notDeepEqual(plan(mix).sends[2],plan(before).sends[2]);
  mix.buses[1].mute=before.buses[1].mute=true;
  assert.ok(putLevels(mix,state,undo));
  assert.deepEqual(mix,before);
});
test('Block snapshot recall and undo on a changing or disconnected endpoint only',()=>{
  for (const id of ['in2','bus.A1']) for (const gate of [{switching:id},{unavailable:new Set([id])}]) {
    const mix=scene(), pending={...state,...gate};
    const snapshot=captureLevels(mix,state,'Mix',[id,'in2:A1','bus.A2']);
    mix.edges[2].gain=-60;
    mix.buses[1].gain=-7;
    const patch=compareLevels(mix,state,snapshot.rows);
    assert.equal(captureLevels(mix,pending,'Old',[id]),null);
    assert.deepEqual(compareLevels(mix,pending,snapshot.rows).map(row=>row.before),[null,null,-7]);
    assert.equal(putLevels(mix,pending,patch),null);
    assert.equal(mix.edges[2].gain,-60);
    assert.equal(mix.buses[1].gain,-7);
    const undo=putLevels(mix,state,patch);
    assert.equal(putLevels(mix,pending,undo),null);
    assert.ok(putLevels(mix,pending,[undo.find(row=>row.id==='bus.A2')]));
    assert.equal(mix.buses[1].gain,-7);
  }
});
test('Reject changed targets, disabled sends and stale gain edits atomically',()=>{
  for (const change of [
    mix=>{mix.buses[0].target='o:'+'f'.repeat(64);},
    mix=>{mix.inputs[1].target='i:'+'a'.repeat(64);},
    mix=>{mix.edges[2].enabled=false;},
    mix=>{mix.edges[2].gain=-1;}
  ]) {
    const mix=scene();
    const snapshot=captureLevels(mix,state,'Play',['in1','in2:A1']);
    mix.inputs[0].gain=-10;
    const preview=compareLevels(mix,state,snapshot.rows);
    change(mix);
    assert.equal(putLevels(mix,state,preview),null);
    assert.equal(mix.inputs[0].gain,-10);
  }
});
test('Applications and rehearsals are ephemeral and old generations cannot be recalled',()=>{
  const mix=scene();
  mix.inputs[0].target='a:619:78342';
  const live={...state,apps:{0:{review:1}}};
  const snap=captureLevels(mix,live,'Play',['in1:A1']);
  assert.equal(temporary(snap),true);
  assert.doesNotMatch(JSON.stringify(snap),/619|78342/);
  assert.deepEqual(readLevels(JSON.stringify([snap])),[]);
  live.apps[0].review++;
  assert.equal(compareLevels(mix,live,snap.rows)[0].before,null);
  assert.equal(temporary(captureLevels(studioMix(2,2,true),state,'Test',['in1'])),true);
});
test('Undo refuses a later level edit and stored snapshots drop extra fields',()=>{
  const mix=scene();
  const snapshot=captureLevels(mix,state,'Set',['in2']);
  mix.inputs[1].gain=4;
  const undo=putLevels(mix,state,compareLevels(mix,state,snapshot.rows));
  mix.inputs[1].gain=-8;
  assert.equal(putLevels(mix,state,undo),null);
  assert.equal(mix.inputs[1].gain,-8);
  assert.deepEqual(readLevels(JSON.stringify([{...snapshot,mute:true}])),[snapshot]);
  snapshot.rows[0].gain=20;
  assert.deepEqual(readLevels(JSON.stringify([snapshot])),[]);
});
