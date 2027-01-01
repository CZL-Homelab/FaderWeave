// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { saveScene, studioMix } from '../../packages/routes/studio.mjs';
import { assignRacks, makePreset } from '../../packages/routes/workflow.mjs';
import { createMacro } from '../../apps/studio/macros.mjs';

export function identityFixture() {
  const mix=studioMix(3,2);
  const key=(kind,n)=>kind+':'+String(n).repeat(64);
  const devices=[
    {key:key('i',1),title:'Same mic'},{key:key('i',2),title:'Same mic'},
    {key:'m:player',title:'Player'},{key:key('o',4),title:'Left bus'},{key:key('o',5),title:'Right bus'},
    {key:key('i',3),title:'Same mic'}
  ];
  // Keep B on both outputs. Undo should reconnect just B → A2 after A mutes.
  [...mix.inputs,...mix.buses].forEach((item,i)=>{item.target=devices[i].key;});
  for (const i of [0,2,3,5]) Object.assign(mix.edges[i],{enabled:true,gain:-i-1});
  assignRacks(mix,{'in1:A1':makePreset('voice')});
  mix.macros=[createMacro(mix,{key:'Ctrl+F7',request:'Strip[0].Mute+=1',global:true,title:'A only'})];
  const template=(id,value)=>({id,data:{version:1,name:id,style:{},parts:[{
    x:0,y:0,styles:[{}],graph:{nodes:[{id:'n1',kind:'gain',x:0,y:0,values:[value],bypass:false}],links:[]}
  }]}});
  return {devices,scene:saveScene(mix,'Separate inputs'),templates:[template('First',-3),template('Second',-9)]};
}

// Exercise the packaged Studio renderer with a private WebView stub. It accepts
// messages only in memory and cannot open a file, URL, microphone or system key.
export async function muteIdentityChecks(create) {
  const {devices,scene,templates}=identityFixture();
  const page=await create({catalog:devices});
  const get=s=>page.locator(s), click=k=>get('[data-action="'+k+'"]').first().click();
  const key=k=>page.keyboard.press(k);
  const last=action=>page.evaluate(a=>window.traffic.findLast(m=>m.action===a),action);
  const count=action=>page.evaluate(a=>window.traffic.filter(m=>m.action===a).length,action);
  const saved=()=>page.evaluate(()=>['scenes','templates'].map(k=>localStorage.getItem('fw.studio.'+k+'.v1')));
  const wire=get('.wire[data-path="in2:A2"] .hit');
  const view=get('.graph-workspace .viewport');
  const graph=()=>page.evaluate(()=>[...document.querySelectorAll('.wire,.fx-card,.fx-arc')].map(el=>{
    const {path,fxKey,scope,from,to,port}=el.dataset;
    return [path,fxKey,scope,from,to,port].join('/');
  }).sort());
  const muted=()=>get('.desk .inputs .strip .mute').evaluateAll(items=>items.map(i=>i.getAttribute('aria-pressed')));
  await page.evaluate(({scene,templates})=>{
    localStorage.setItem('fw.studio.scenes.v1',JSON.stringify([scene]));
    localStorage.setItem('fw.studio.templates.v1',JSON.stringify(templates));
  },{scene,templates});
  await page.reload();
  await click('scenes');
  await click('load-scene');
  await click('run-audio');
  await click('confirm-start');
  const start=await last('start'), registration=await last('hotkeys');
  const {run,epoch,keys,slot}=registration;
  assert.equal(start.probe,false);
  assert.deepEqual(start.inputs,devices.slice(0,3).map(d=>d.key));
  assert.equal(run,start.run);
  assert.equal(slot,1);
  assert.deepEqual(keys,[scene.macros[0].key]);
  assert.equal(registration.toggle,keys[0]);
  assert.deepEqual(scene.macros[0].bindings,[['in1',devices[0].key]]);
  const trigger=serial=>page.evaluate(data=>window.respond({...data,time:Date.now()}),
    {type:'hotkey',run,epoch,key:keys[0],serial});
  const original=await saved();

  await click('graph');
  await click('fit');
  await wire.waitFor({state:'attached'});
  const layout=await graph();
  assert.ok(layout.some(id=>id.includes('in1:A1/')));
  await get('[data-canvas-templates]').click();
  await get('[data-template-list]').selectOption('First');
  await get('[data-template-compare]').click();
  assert.match(await get('[data-template-fields]').innerText(),/-3 → -9 dB/);
  await get('[data-template-part]').selectOption('1');
  await get('[data-template-hide-layout]').check();
  assert.match(await get('[data-template-fields]').innerText(),/-3 → -9 dB/);
  await get('[data-template-back]').click();
  await get('[data-template-list]').selectOption('Second');
  await get('[data-template-compare]').click();
  assert.match(await get('[data-template-fields]').innerText(),/-9 → -3 dB/);
  await key('Escape');
  await get('.canvas-dialog').waitFor({state:'detached'});
  assert.deepEqual(await graph(),layout);
  assert.deepEqual(await saved(),original);
  assert.equal(await count('media'),0);
  assert.equal(await count('mix'),0);
  assert.ok(await get('#bar [data-action=undo]').isDisabled());

  await click('media-player');
  await click('media-file');
  const reply=state=>page.evaluate(data=>window.respond(data),{type:'media',run,slot:3,state,seconds:0});
  await reply('idle');
  const url='https://media.example.invalid/voice.wav';
  await get('#media-link').fill(url);
  await click('media-url');
  await reply('idle');
  await key('Escape');
  assert.deepEqual(await page.evaluate(()=>window.traffic.filter(m=>m.action==='media')),[
    {action:'media',op:'file',run,slot:3},{action:'media',op:'url',run,slot:3,url}
  ]);
  assert.equal(await count('hotkeys'),1);
  assert.equal(await count('mix'),0);
  assert.deepEqual(await saved(),original);

  // Use a point on the actual SVG path. The centre of its bounding box can
  // be on another cable, a label or a card.
  const point=await wire.evaluate(path=>{
    for (const f of [.5,.65,.35,.8,.2,.9,.1]) {
      const {x,y}=path.getPointAtLength(f*path.getTotalLength()).matrixTransform(path.getScreenCTM());
      if (document.elementFromPoint(x,y)===path) return {x,y};
    }
  });
  assert.ok(point);
  await page.mouse.click(point.x,point.y,{button:'right'});
  await get('[data-patch=disconnect]').click();
  assert.equal(await wire.count(),0);
  const cut=structuredClone(start.plan);
  cut.sends[3]=[0,0];
  assert.deepEqual((await last('mix')).plan,cut);
  await trigger(1);
  assert.deepEqual(await last('keyState'),{action:'keyState',run,epoch,muted:true,serial:1});
  cut.sends[0]=[0,0];
  assert.deepEqual((await last('mix')).plan,cut);
  await view.focus();
  await key('Control+z');
  const expected=structuredClone(start.plan);
  expected.sends[0]=[0,0];
  assert.deepEqual((await last('mix')).plan,expected);
  assert.deepEqual(await graph(),layout);
  await view.focus();
  await key('Control+z');
  assert.equal(await count('mix'),3);
  assert.equal(await count('keyState'),1);
  assert.deepEqual(await saved(),original);
  await click('mixer');
  assert.deepEqual(await muted(),['true','false','false']);
  await click('save');
  await get('#scene-title').fill('After undo');
  await click('save-scene');
  const [after,library]=await saved(), copy=structuredClone(scene);
  copy.title='After undo';
  copy.inputs[0].mute=true;
  assert.deepEqual(JSON.parse(after),[copy,scene]);
  assert.equal(library,original[1]);
  assert.ok(!after.includes(url));

  // A disappears. B and the spare have the same display name as A.
  await click('stop-engine');
  await get('[data-action=probe]').waitFor();
  await page.evaluate(()=>{window.holdScan=true;});
  const missing=()=>page.evaluate(devices=>window.respond({type:'catalog',devices}),devices.slice(1));
  await click('run-audio');
  await missing();
  const choice=get('[data-slot=in1] select');
  assert.equal(await choice.inputValue(),devices[0].key);
  assert.ok(await choice.locator('option:checked').isDisabled());
  assert.ok(await get('#form-error').isVisible());
  assert.equal(await count('start'),1);
  await trigger(2);
  assert.equal(await count('keyState'),1);
  await choice.selectOption(devices[5].key);
  await click('apply-devices');
  await click('run-audio');
  await missing();
  await click('confirm-start');
  const next=await last('start');
  assert.notEqual(next.run,run);
  assert.deepEqual(next.inputs,[devices[5].key,devices[1].key,'m:player']);
  assert.equal(await count('hotkeys'),1);
  await trigger(3);
  assert.deepEqual(await muted(),['true','false','false']);
  assert.deepEqual(next.plan.sends,expected.sends);
  assert.equal(await count('mix'),3);
  assert.equal(await count('keyState'),1);
  await key('F8');
  await get('[data-action=probe]').waitFor();
  await page.close();
}
