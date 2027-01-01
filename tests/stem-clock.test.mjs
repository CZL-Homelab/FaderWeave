// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { interviewMix } from '../apps/studio/interview.mjs';
import { stemClock } from './research/stem-clock.mjs';

const approval={local:true,confirmed:true};

test('one programme clock keeps silent stem intervals and drains all three tracks',()=>{
  const clock=stemClock(), mix=interviewMix();
  assert.equal(clock.begin({local:false,confirmed:true}),null);
  assert.equal(clock.begin({local:true,confirmed:false}),null);
  const take=clock.begin(approval);
  assert.ok(take);
  assert.equal(clock.begin(approval),null);
  const offer=(first,count)=>clock.offer(take,mix,first,count);
  assert.deepEqual(offer(0,480),{first:0,count:480,programme:23,host:1,guest:2});
  mix.inputs[0].mute=true;
  assert.deepEqual(offer(480,480),{first:480,count:480,programme:22,host:0,guest:2});
  mix.buses[1].mute=true;
  assert.deepEqual(offer(960,64),{first:960,count:64,programme:0,host:0,guest:0});
  clock.stop(take);
  assert.equal(offer(1024,480),null);
  for (const track of [0,2]) clock.acknowledge(take,track,1024);
  assert.equal(clock.status().phase,'draining');
  assert.equal(clock.begin(approval),null);
  clock.acknowledge(take,1,1024);
  assert.deepEqual(clock.status(),{phase:'complete',reason:null,accepted:1024,written:[1024,1024,1024]});
});

test('one stalled stem rejects the first over-budget block for the whole take',()=>{
  const clock=stemClock(), mix=interviewMix(), take=clock.begin(approval);
  for (let i=0;i<64;i++) {
    assert.ok(clock.offer(take,mix,i*1024,1024));
    for (const track of [0,1]) clock.acknowledge(take,track,(i+1)*1024);
  }
  assert.equal(clock.offer(take,mix,65536,1),null);
  clock.stop(take);
  clock.writeFailure(take);
  assert.deepEqual(clock.status(),{phase:'failed',reason:'overflow',accepted:65536,written:[65536,65536,0]});
  assert.equal(clock.begin({local:true}),null);
  const next=clock.begin(approval);
  assert.notEqual(next,take);
  assert.equal(clock.offer(take,mix,0,1),null);
  clock.acknowledge(take,0,65536);
  clock.stop(take);
  assert.ok(clock.offer(next,mix,0,1));
  assert.deepEqual(clock.status().written,[0,0,0]);
});

test('gaps, repeats, an invalidated probe and write failures cannot complete a take',()=>{
  for (const [expected,interrupt] of [
    ['clock',(clock,t,mix)=>clock.offer(t,mix,481,480)],
    ['clock',(clock,t,mix)=>clock.offer(t,mix,0,480)],
    ['interrupted',(clock,t,mix)=>clock.offer(t,{...mix,probe:false},480,480)],
    ['write',(clock,t)=>clock.acknowledge(t,2,481)],
    ['write',(clock,t)=>{ clock.stop(t); clock.writeFailure(t); }],
    ['limit',(clock,t,mix)=>clock.offer(t,mix,480,715827875)]
  ]) {
    const clock=stemClock(), mix=interviewMix(), t=clock.begin(approval);
    clock.offer(t,mix,0,480);
    interrupt(clock,t,mix);
    assert.equal(clock.status().reason,expected);
    assert.equal(clock.status().phase,'failed');
    assert.equal(clock.status().accepted,480);
  }
});

test('a full window can drain and resume, only acknowledged intervals free space',()=>{
  const clock=stemClock(), mix=interviewMix(), empty=clock.begin(approval);
  clock.stop(empty);
  assert.equal(clock.status().reason,'empty');
  const token=clock.begin(approval);
  assert.ok(clock.offer(token,mix,0,65536));
  for (const track of [2,0,1]) clock.acknowledge(token,track,480);
  assert.equal(clock.offer(token,mix,65536,480).first,65536);
  clock.acknowledge(token,1,479);
  assert.equal(clock.status().reason,'write');
  assert.equal(clock.status().accepted,66016);
});
