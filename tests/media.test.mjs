// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { studioMix, routingIssue, saveScene, loadScene, plan } from '../packages/routes/studio.mjs';
import { reviewedDevice, sanitizeCatalog } from '../apps/studio/devices.mjs';
import { mediaUrl, mediaMessages, mountMedia } from '../apps/studio/media.mjs';
import { describePlayer, directLinkIssue } from '../packages/routes/media-source.mjs';
import { platform } from '../apps/studio/host.mjs';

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

test('an assigned player explains both local choices before start without requesting a source',()=>{
  for (const lang of [0,1]) {
    const mix=studioMix(1,1);
    mix.inputs[0].target='m:player';
    const before=structuredClone(mix);
    const model={mix,inUse:false,t:key=>mediaMessages[key]?.[lang] ?? key};
    const panel={open:false,dataset:{}};
    const seen=[];
    const player=mountMedia({model,panel,state:{phase:'idle',run:0},
      post:()=>assert.fail('no request while stopped'),
      show(form,html){panel.dataset.form=form;panel.open=true;seen.push(html);}});
    player.handle('media-player');
    player.handle('media-file');
    player.handle('media-url');
    assert.equal(seen.length,1);
    assert.match(seen[0],/data-media-source="file"/);
    assert.match(seen[0],/data-media-source="https"/);
    assert.match(seen[0],/32 MiB/);
    assert.match(seen[0],/60/);
    assert.doesNotMatch(seen[0],/data-action="media-|id="media-link"/);
    assert.deepEqual(mix,before);
    model.live=true;
    player.handle('media-player');
    model.live=false;
    mix.probe=true;
    player.handle('media-player');
    assert.equal(seen.length,1);
  }
});

test('desktop capabilities use a frozen allowlist without granting playback or carrying state',async()=>{
  const data={kind:'player',id:'m:player',file:true,https:true};
  const player=describePlayer(data);
  assert.deepEqual(player,data);
  assert.deepEqual(platform.player,player);
  assert.ok(Object.isFrozen(platform.player));
  data.file=false;
  assert.equal(player.file,true);
  assert.deepEqual(describePlayer(data),data);
  for (const invalid of [null,[],Object.create(player),{...player,kind:'stream'},
    {...player,file:false,https:false},{...player,slot:1},{...player,run:2},{...player,phase:'idle'},
    Object.defineProperty({...player},'path',{value:'hidden'}),
    {...player,get file(){assert.fail('must not invoke getters');}}]) {
    assert.equal(describePlayer(invalid),null);
  }
  const previous=globalThis.window;
  try {
    for (const name of ['macos','linux']) {
      globalThis.window={faderweave:{platform:name,player}};
      const host=await import('../apps/studio/host.mjs?media-'+name);
      assert.equal(host.platform.player,null);
    }
  } finally {
    if (previous===undefined) delete globalThis.window;
    else globalThis.window=previous;
  }
});

test('direct link errors have bilingual, source-free reasons and the native length limit',()=>{
  const longest='https://audio.example/'.padEnd(2048,'a');
  assert.equal(directLinkIssue(longest),'');
  for (const [value,category] of [
    [null,'missing'],['','missing'],[longest+'a','length'],['file:///a.wav','scheme'],
    ['https://audio.example:443/a','port'],['https://audio.example/','path'],
    ['https://audio.example','path'],['https://.example/path','host'],
    ['https://audio.example/file#part','characters'],['https://audio.example/a b','characters']
  ]) {
    assert.equal(directLinkIssue(value),category);
    assert.equal(mediaUrl(value),false);
    const messages=mediaMessages['mediaLink_'+category];
    assert.equal(messages.length,2);
    for (const message of messages) {
      assert.ok(message.length>0);
      assert.doesNotMatch(message,/audio\.example|file:\/\//);
    }
  }
});

test('old receipts, hidden controls and non-running panels cannot select a new source',()=>{
  const mix=studioMix(1,1);
  mix.inputs[0].target='m:player';
  const model={mix,inUse:true,t:key=>key},state={phase:'running',run:7};
  const input={value:'',removeAttribute(){},setAttribute(){},focus(){}};
  const panel={open:true,dataset:{form:'media'},querySelector:s=>s==='#media-link'?input:{}};
  const requests=[];
  const media=mountMedia({model,state,panel,post:data=>requests.push(data)});
  const receipt={run:7,slot:1,state:'loading',seconds:0};
  media.receive(receipt);
  for (const change of [{run:6},{slot:2},{state:['ended']},{seconds:-1}]) {
    media.receive({...receipt,state:'ended',...change});
    media.handle('media-file');
  }
  input.value='https://audio.example/file';
  media.handle('media-url');
  assert.deepEqual(requests,[]);
  media.receive({...receipt,state:'failed'});
  media.handle('media-file');
  assert.deepEqual(requests,[{action:'media',op:'file',run:7,slot:1}]);
  assert.equal(input.value,'');
  panel.open=false;
  media.handle('media-file');
  panel.open=true;
  state.phase='closing';
  media.handle('media-file');
  assert.equal(requests.length,1);
});
