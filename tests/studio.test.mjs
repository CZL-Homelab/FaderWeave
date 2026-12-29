// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { channels, inputGate, trace, warnings } from '../packages/routes/mix.mjs';
import { configure, loadScene, plan, readScenes, routingIssue, saveScene, studioMix } from '../packages/routes/studio.mjs';
import { desktopObserver } from '../apps/studio/observer.mjs';

const endpoint = (type,id) => type + ':' + String(id).repeat(64);
const bind = (key,alias='') => ({target:key, alias, src:'Ephemeral device label'});
function setup() {
  return configure(studioMix(),[bind(endpoint('i',1)),bind('a:500:2000')],[bind(endpoint('o',2)),bind(endpoint('o',3))]);
}

test('Every native send follows the displayed trace. In Studio, mute wins over solo', () => {
  const mix = setup();
  for (const item of channels(mix)) item.gain = 0;
  for (const edge of mix.edges) edge.enabled = true;
  for (let bits=0;bits<256;++bits) {
    mix.inputs[0].mute = Boolean(bits & 1);
    mix.inputs[0].solo = Boolean(bits & 2);
    mix.inputs[1].solo = Boolean(bits & 4);
    mix.inputs[1].mute = Boolean(bits & 8);
    mix.buses[0].mute = Boolean(bits & 16);
    mix.edges[0].enabled = Boolean(bits & 32);
    mix.edges[1].gain = bits & 64 ? -60 : 0;
    mix.inputs[1].gain = bits & 128 ? -60 : 0;
    const paths = trace(mix);
    const { sends } = plan(mix);
    assert.equal(paths[0].open, !(bits & 1) && (!(bits & 4) || Boolean(bits & 2)) && !(bits & 16) && Boolean(bits & 32));
    assert.deepEqual(sends, paths.map(edge => edge.open ? [1,1] : [0,0]));
    if (mix.inputs[0].mute) assert.equal(inputGate(mix,mix.inputs[0]), 'muted');
    assert.deepEqual(warnings(mix), []);
  }
});

test('Gain staging, stereo balance, voice processing and empty endpoints', () => {
  const mix = setup();
  mix.edges[0].enabled = true;
  mix.edges[0].gain = -8;
  mix.inputs[0].pan = 50;
  mix.inputs[0].gate = true;
  const { sends, processing } = plan(mix);
  assert.deepEqual(sends[0], [0.05,0.1]);
  assert.deepEqual(processing[0], [false,true,false]);
  mix.inputs[0].pan = -100;
  assert.deepEqual(plan(mix).sends[0], [0.1,0]);
  mix.buses[0].target = '';
  assert.equal(trace(mix)[0].reason,'unassigned');
  assert.deepEqual(plan(mix).sends[0], [0,0]);
  const full = studioMix(8,4,true);
  assert.equal(plan(full).sends.length,32);
  assert.throws(() => studioMix(9,1));
  assert.throws(() => studioMix(0,1));
  assert.throws(() => studioMix(1,9));
});

test('Device selection rejects duplicates, missing endpoints and direct loopback', () => {
  assert.equal(routingIssue(studioMix()),'needDevices');
  const mix = setup();
  assert.equal(routingIssue(mix),'needSend');
  mix.edges[0].enabled = true;
  assert.equal(routingIssue(mix),'');
  assert.equal(routingIssue(mix,new Set()),'missingDevice');
  mix.buses[1].target = mix.buses[0].target;
  assert.equal(routingIssue(mix),'duplicateDevice');
  mix.inputs[0].target = endpoint('l',2);
  assert.equal(routingIssue(mix),'feedbackLoop');
  assert.throws(() => configure(mix,[bind('arbitrary')],[bind(endpoint('o',3))]));
});

test('Changing devices resets only affected sends. Merely renaming a strip preserves them', () => {
  let mix = setup();
  for (const edge of mix.edges) { edge.enabled = true; edge.gain = -12; }
  mix = configure(mix,[bind(endpoint('i',1),'Mic'),bind('a:500:2000')],mix.buses);
  assert.ok(mix.edges.every(edge => edge.enabled));
  mix.inputs[1].mute = mix.buses[1].mute = true;
  mix = configure(mix,[mix.inputs[0],bind('a:500:2001')],[mix.buses[0],bind(endpoint('o',4))]);
  assert.ok(mix.inputs[1].mute && mix.buses[1].mute);
  assert.deepEqual(mix.edges.map(edge => edge.enabled),[true,false,false,false]);
  assert.deepEqual(mix.edges.map(edge => edge.gain),[-12,0,0,0]);
});

test('Local scene round-trip strips process identity, process paths, live fields and external labels', () => {
  const mix = setup();
  mix.inputs[0].alias = '播客';
  mix.inputs[1].solo = true;
  mix.inputs[1].ephemeral = 'no export';
  for (const edge of mix.edges) edge.enabled = true;
  const scene = saveScene(mix,'\u202e Studio A  ');
  assert.equal(scene.title,'Studio A');
  assert.doesNotMatch(JSON.stringify(scene),/a:500|Ephemeral|ephemeral|no export/);
  const other = loadScene(scene);
  assert.equal(other.inputs[0].alias,'播客');
  assert.equal(other.inputs[1].target,'');
  assert.equal(other.inputs[1].solo,false);
  assert.equal(other.inputs[0].src,'');
  assert.deepEqual(other.edges.map(edge => edge.enabled),[true,true,false,false]);
  assert.throws(() => saveScene(studioMix(4,2,true),'A'));
  assert.deepEqual(readScenes('oops'),[]);
  for (const change of [
    x => x.inputs[0].gain = 9000, x => x.inputs[1].target = 'a:500:2000',
    x => x.outputs[0].target = x.outputs[1].target, x => x.sends.pop(),
    x => x.inputs[1].mute = 1, x => x.inputs[0].target = endpoint('o',5)
  ]) {
    const bad = structuredClone(scene);
    change(bad);
    assert.throws(() => loadScene(bad));
    assert.deepEqual(readScenes(JSON.stringify([bad,scene])), [scene]);
  }
});

test('Native Hydra client rejects stale frames, closes on authentication errors and never forwards a generic send', async () => {
  const writes = [], events = [];
  const observer = desktopObserver(data => writes.push(data));
  const connect = () => observer.connect({port:6981,code:'TEST-2345',emit:event => events.push(event)});
  connect();
  await Promise.resolve();
  observer.accept({id:1,kind:'text',data:'{"t":"auth","ok":true}'});
  observer.disconnect();
  connect();
  await Promise.resolve();
  observer.accept({id:1,kind:'text',data:'broken'});
  assert.equal(events.at(-1).phase,'connecting');
  observer.accept({id:2,kind:'text',data:'{"t":"auth","ok":false}'});
  assert.equal(events.at(-1).why,'code');
  assert.deepEqual(writes.map(item => item.action), ['observe','disconnect','observe','disconnect']);
  observer.disconnect();
});
