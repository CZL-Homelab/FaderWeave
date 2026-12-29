// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { interviewMix, listenerPolicy, listenerVoices, musicDuckKeys, returnsToSelf } from '../apps/studio/interview.mjs';
import { newRoom, newEcho, newEarly, wetSettings, validWet } from '../apps/studio/ambience.mjs';
import { loadScene, plan, saveScene, studioMix } from '../packages/routes/studio.mjs';

test('Listener identity belongs to a probe slot, independent of names and manual sends',()=>{
  const mix = interviewMix();
  assert.equal(listenerPolicy(studioMix(5,4,true),3),null);
  for (const id of [0,5,3.5,'3',NaN,null,undefined]) assert.equal(listenerPolicy(mix,id),null);
  for (const item of [...mix.inputs,...mix.buses]) item.alias='Same';
  for (const edge of mix.edges) edge.enabled=true;
  const snapshot = structuredClone(mix);
  const before = plan(mix);
  for (const [j,excluded] of [0,0,10,12].entries()) {
    const policy = listenerPolicy(mix,j+1);
    assert.equal(policy.bus,mix.buses[j]);
    assert.equal(policy.excluded,excluded);
  }
  assert.deepEqual(plan(mix),before);
  assert.deepEqual(mix,snapshot);
  assert.equal(returnsToSelf(mix).length,5);
});

test('Guest previews quarantine OBS even when the current programme excludes the guest',()=>{
  for (const id of [3,4]) {
    for (let flags=0;flags<32;flags++) {
      const mix = interviewMix();
      const own = id-2;
      mix.edges[own*4+1].enabled=false;
      for (let i=0;i<5;i++) mix.edges[i*4+id-1].enabled=Boolean(flags & (1<<i));
      const {excluded} = listenerPolicy(mix,id);
      assert.equal(excluded,(1<<own) | (1<<3));
    }
  }
});

test('Refuse unknown returns, intermediate buses, replaced endpoints and malformed sends',()=>{
  for (const change of [
    m=>{m.probe=false;}, m=>{m.rehearsal=false;},
    m=>{m.inputs[1].target='probe2';}, m=>{m.buses[3].target='null0';},
    m=>{m.edges[4].sourceNode='bus.A2';}, m=>{m.edges[9].destinationNode='bus.A3';},
    m=>{m.edges[3]=m.edges[4];}, m=>{m.edges.reverse();}, m=>{delete m.edges[5];},
    m=>{m.inputs.reverse();}, m=>{m.buses.reverse();}, m=>{m.edges.pop();},
    m=>{m.edges[1].via='bus.A3';}, m=>{m.busLinks=[['A2','A1'],['A1','A3']];},
    m=>{m.returns={in5:'A2'};}, m=>{m.sidechains=[['in2','in5']];}
  ]) {
    const mix = interviewMix();
    change(mix);
    for (const id of [3,4]) assert.equal(listenerPolicy(mix,id),null);
  }
});

test('Voice keys respect all listener exclusions, solo, closed music and independent B faders',()=>{
  const mix = interviewMix();
  const levels = mix.inputs.map(({gain})=>[gain,gain]);
  for (const edge of mix.edges) edge.enabled=true;
  const keys = ()=>[1,2,3,4].map(i=>musicDuckKeys(mix,i,levels));
  assert.deepEqual(keys(),[7,7,5,3]);
  for (let mask=0;mask<32;mask++) {
    mix.inputs.forEach((input,i)=>{input.mute=!(mask & (1<<i));});
    assert.deepEqual(keys(),[7,7,5,3].map(allowed=>mask & 16 ? allowed & mask : 0));
  }
  levels[0][1]=-60;
  assert.deepEqual(keys(),[6,6,4,2]);
  mix.inputs[1].solo=true;
  assert.deepEqual(keys(),[0,0,0,0]);
  mix.inputs[4].solo=true;
  assert.deepEqual(keys(),[2,2,0,2]);
  mix.buses[3].mute=true;
  assert.deepEqual(keys(),[2,2,0,0]);
  levels[4][1]=-60;
  assert.deepEqual(keys(),[0,0,0,0]);
  levels[4][1]=0;
  mix.sidechains=[['bus.A2','in5']];
  assert.deepEqual(keys(),[0,0,0,0]);
});

test('All wet sends use audible voices only, independently of the player and sidechains',()=>{
  const mix = interviewMix(), room = newRoom(), echo = newEcho(), early = newEarly();
  assert.ok(!room.enabled && !echo.enabled && !early.enabled);
  const levels = mix.inputs.map(({gain})=>[gain,gain]);
  for (const edge of mix.edges) edge.enabled=true;
  for (const [j,expected] of [7,7,5,3].entries()) {
    for (let mask=0;mask<32;mask++) {
      mix.inputs.forEach((input,i)=>{input.mute=!(mask & (1<<i));});
      const keys = listenerVoices(mix,j+1,levels);
      assert.equal(keys,expected & mask);
      for (const [kind,send] of Object.entries({room,echo,early})) {
        const draft = wetSettings(kind,send,keys);
        const proof = {...draft,mask:keys,peakDb:-20,truncated:false};
        if (kind==='early') Object.assign(proof,{hz:48000,frames:4096,taps:64});
        assert.equal(validWet(kind,proof,draft),keys!==0);
        assert.equal(validWet(kind,{...proof,mask:keys|8},draft),false);
        assert.equal(validWet(kind,{...proof,mask:7},draft),keys===7);
      }
    }
  }
  mix.inputs[1].solo=true;
  assert.equal(listenerVoices(mix,3,levels),0);
  assert.equal(listenerVoices(mix,4,levels),2);
  levels[1][1]=-60;
  assert.equal(listenerVoices(mix,4,levels),0);
  levels[1]=[-60,12];
  assert.equal(listenerVoices(mix,4,levels),0);
  levels[1]=[-3,12];
  mix.returns={in2:'bus.A3'};
  assert.equal(listenerVoices(mix,4,levels),0);
  assert.deepEqual(room.sends,[-15,-15,-15]);
  assert.deepEqual(echo.sends,[-12,-12,-12]);
  assert.deepEqual(early.sends,[-15,-15,-15]);
});

test('Wet drafts cannot activate a v1 scene or reopen a muted or excluded voice',()=>{
  const mix = interviewMix();
  const levels = mix.inputs.map(({gain})=>[gain,gain]);
  const dry = plan(mix);
  const submix = {};
  for (const [kind,create] of Object.entries({room:newRoom,echo:newEcho,early:newEarly})) {
    const draft = create();
    draft.enabled=true;
    draft.sends.fill(0);
    const msg = wetSettings(kind,draft,listenerVoices(mix,3,levels));
    submix[kind]=msg;
    assert.deepEqual(msg.sends,[0,-60,0]);
    const held = {...msg,mask:1,peakDb:-12,truncated:true};
    if (kind==='early') Object.assign(held,{hz:48000,taps:64,frames:4096});
    assert.ok(validWet(kind,held,msg));
    assert.ok(!validWet(kind,{...held,mask:3},msg));
    const fresh = create();
    assert.ok(!fresh.enabled && fresh.sends.every(db=>db<0));
  }
  assert.deepEqual(plan(mix),dry);
  assert.throws(()=>saveScene(mix,'Probe'));
  const legacy = saveScene(studioMix(5,4,false),'Interview');
  const restored = loadScene({...legacy,submix});
  assert.equal(listenerPolicy(restored,3),null);
  assert.deepEqual(saveScene(restored,legacy.title),legacy);
  assert.deepEqual(plan(restored),plan(loadScene(legacy)));
});
