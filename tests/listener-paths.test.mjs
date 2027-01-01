// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { interviewMix, listenerPolicy, musicDuckKeys } from '../apps/studio/interview.mjs';
import { plan } from '../packages/routes/studio.mjs';
import { listenerPaths } from './research/listener-paths.mjs';

function allSends() {
  const mix=interviewMix();
  for (const item of [...mix.inputs,...mix.buses]) item.alias='Same';
  for (const edge of mix.edges) edge.enabled=true;
  return mix;
}

const voices=[
  {id:'n1',kind:'sum',inputs:['in1','in2']},
  {id:'n2',kind:'sum',inputs:['n1','in3']}
];
const preview=[
  ...voices,
  {id:'n3',kind:'delay',inputs:['n2']},
  {id:'n4',kind:'sum',inputs:['n3','in4']},
  {id:'n5',kind:'shared',inputs:['n4']},
  {id:'n6',kind:'duck',inputs:['in5'],key:'n2'},
  {id:'n7',kind:'sum',inputs:['n5','n6']},
  {id:'n8',kind:'meter',inputs:['n7']}
];

test('guest exclusion precedes delays, opaque returns and sidechain detection',()=>{
  const mix=allSends(), before=plan(mix);
  const hear=(listener,id)=>listenerPaths(mix,listener,preview,id);
  assert.deepEqual(hear(2,'n7'),{audio:31,triggers:7,closed:[]});
  for (const [guest,other] of [[3,5],[4,3]]) {
    assert.equal(hear(guest,'n4').audio,other,'rebuild without guest and OBS');
    assert.deepEqual(hear(guest,'n7'),{audio:16,triggers:other,closed:['n5']});
  }
  assert.deepEqual(plan(mix),before);
  assert.equal(listenerPolicy({...mix,sidechains:[['in1','in5']]},3),null);
});

test('detector inputs follow Studio policy without entering the player signal',()=>{
  const mix=allSends();
  for (const who of [1,2,3,4]) {
    for (let mask=0;mask<32;mask++) {
      mix.inputs.forEach((input,i)=>{input.mute=!(mask & (1<<i));});
      const levels=mix.inputs.map(i=>[i.gain,i.gain]);
      const {audio,triggers}=listenerPaths(mix,who,preview,'n6');
      assert.equal(audio,mask & 16);
      assert.equal(triggers,musicDuckKeys(mix,who,levels));
    }
  }
  mix.buses[1].mute=true;
  assert.deepEqual(listenerPaths(mix,2,preview,'n7'),{audio:0,triggers:0,closed:['n5']});
});

test('a meter cannot feed audio or a key, and even an unused trigger cycle fails',()=>{
  const mix=allSends(), before=structuredClone(mix);
  const invalid=(nodes,output='n6')=>assert.throws(()=>listenerPaths(mix,3,nodes,output),/Invalid listener path/);
  invalid(preview,'n8');
  for (const extra of [
    {id:'n9',kind:'duck',inputs:['in5'],key:'n8'},
    {id:'n9',kind:'sum',inputs:['n8','in2']},
    {id:'n9',kind:'delay',inputs:['bus.A2']},
    {id:'n9',kind:'unknown',inputs:['in2']},
    {id:'n9',kind:'delay',inputs:['in2'],key:'in1'},
    preview[0]
  ]) invalid([...preview,extra]);
  invalid([...preview,{id:'n9',kind:'duck',inputs:['in5'],key:'n10'},
    {id:'n10',kind:'delay',inputs:['n9']}]);
  invalid(Array(17).fill(preview[0]));
  assert.deepEqual(mix,before);
});

test('malformed gates and switched identities fail closed before a preview',()=>{
  for (const tamper of [
    m=>{m.edges[0].enabled='false';},
    m=>{m.inputs[0].gain=NaN;},
    m=>{m.buses[1].mute=0;},
    m=>{m.inputs[1].target='probe0';},
    m=>{m.edges[1].gain=13;},
    m=>{m.edges[5].rackClosed='false';}
  ]) {
    const mix=allSends();
    tamper(mix);
    assert.throws(()=>listenerPaths(mix,2,preview,'n7'),/Invalid listener path/);
  }
});
