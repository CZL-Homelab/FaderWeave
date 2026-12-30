// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { studioMix, routingIssue, saveScene, loadScene, plan } from '../packages/routes/studio.mjs';
import { reviewedDevice, sanitizeCatalog } from '../apps/studio/devices.mjs';
import { mediaUrl } from '../apps/studio/media.mjs';

test('Studio accepts one player input, never an arbitrary path, stream or output',()=>{
  const entry={key:'m:player',title:'Media'};
  const catalog=sanitizeCatalog([entry]);
  assert.equal(catalog[0].key,entry.key);
  assert.equal(sanitizeCatalog([entry,entry]),null);
  assert.equal(sanitizeCatalog([{...entry,key:'m:https://audio.example/file.wav'}]),null);
  const mix=reviewedDevice(studioMix(),'in1',entry);
  mix.buses[0].target='o:'+'4'.repeat(64);
  mix.edges[0].enabled=true;
  mix.inputs[0].src='https://audio.example/private';
  assert.equal(routingIssue(mix),'');
  assert.ok(plan(mix).sends[0][0]>0);
  mix.inputs[0].mute=true;
  assert.deepEqual(plan(mix).sends[0],[0,0]);
  const scene=saveScene(mix,'Routing');
  assert.doesNotMatch(JSON.stringify(scene),/https|private/);
  const loaded=loadScene(scene);
  assert.equal(loaded.inputs[0].target,'m:player');
  assert.ok(loaded.inputs[0].mute);
  assert.ok(loaded.edges[0].enabled);
  loaded.inputs[1].target=entry.key;
  assert.equal(routingIssue(loaded),'duplicateDevice');
  scene.outputs[0].target=entry.key;
  assert.throws(()=>loadScene(scene));
  scene.outputs[0].target=mix.buses[0].target;
  scene.inputs[0].target='m:player/path';
  assert.throws(()=>loadScene(scene));
});

test('Direct media entry rejects credentials, local paths and alternate protocols before contacting the host',()=>{
  assert.ok(mediaUrl('https://audio.example/file.wav?q=1'));
  const account=new URL('https://audio.example/name');
  account.username='example';
  for (const value of ['','audio.mp3','file:///a.mp3','http://audio.example/test.wav',
    account.href,'https://audio.example:5000/a',
    'https://audio.example/a#part','https://audio.example/\nb','https://audio.example/a\\b',
    'https://.example/path','https://audio..example/path','https://audio.example/'+ 'x'.repeat(2048)]) {
    assert.equal(mediaUrl(value),false);
  }
});
