// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { studioMix } from '../packages/routes/studio.mjs';
import { pathEvidence } from '../apps/studio/signals.mjs';

test('Path evidence keeps independent blockers and unrelated open feeds',()=>{
  const mix = studioMix(4,2,true);
  const read = ()=>pathEvidence(mix,0,1);
  assert.equal(read().others,1);
  mix.inputs[0].mute=true;
  mix.inputs[0].solo=true;
  mix.edges[1].gain=-60;
  mix.buses[1].mute=true;
  assert.equal(read().source,'muted');
  assert.equal(read().send,'sendOff');
  assert.equal(read().output,'busMuted');
  assert.equal(read().others,0);
  mix.inputs[0].solo=mix.inputs[0].mute=mix.buses[1].mute=false;
  mix.inputs[2].solo=true;
  assert.equal(read().source,'otherSolo');
  assert.equal(read().others,1);
  assert.equal(pathEvidence(mix,0,0).send,'disconnected');
});
