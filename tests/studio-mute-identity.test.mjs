// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { createDom, fire } from './canvas-dom-shim.mjs';
import { translator } from '../apps/console/i18n.mjs';

test('canvas Disconnect send can be undone across a global mic mute without restoring the earlier mix',async t=>{
  const dom=createDom(), {win,doc,body}=dom;
  Object.assign(globalThis,{innerWidth:1200,innerHeight:800});
  let board,receive;
  t.after(()=>{
    board?.dispose();
    dom.uninstall();
    delete globalThis.innerWidth;
    delete globalThis.innerHeight;
  });
  const sent=[];
  const alerts=doc.createElement('div');
  alerts.id='alerts';
  body.append(alerts);
  win.chrome={webview:{
    addEventListener(type,handler) { if (type==='message') receive=data=>handler({data}); },
    postMessage(data) { if (typeof data!=='string') sent.push(data); }
  }};
  const {mountStudio,canvasHistory,mixSnapshot}=await import('../apps/studio/studio.mjs');
  const {identityFixture}=await import('./desktop/mute_identity_checks.mjs');
  const {saveScene,configure,routingIssue}=await import('../packages/routes/studio.mjs');
  const {compareRevisions}=await import('../apps/studio/template-revisions.mjs');
  const {devices,scene,templates}=identityFixture();
  localStorage.setItem('fw.studio.scenes.v1',JSON.stringify([scene]));
  const model={lang:'en',positions:new Map(),past:[],future:[]};
  const history=canvasHistory();
  const studio=mountStudio({model,render(){},receive(){},changeContext(mix,selected){Object.assign(model,{mix,selected});},
    apply(change,defer,graph) {
      const before=mixSnapshot(model.mix);
      change();
      if (graph) history.mark(before,model.mix);
      model.past.push(before);
      studio.commit();
    }});
  model.t=translator('en',studio.messages);
  const panel=doc.querySelector('#studio-panel');
  panel.showModal=()=>{panel.open=true;};
  panel.close=()=>{panel.open=false;};
  const last=action=>sent.findLast(m=>m.action===action);
  studio.action('load-scene',null,{dataset:{index:'0'}});
  receive({type:'catalog',devices});
  studio.action('run-audio');
  receive({type:'catalog',devices});
  studio.action('confirm-start');
  const {run,plan}=last('start');
  receive({type:'engine',run,state:'running',buffer:480});
  const {epoch,keys,slot}=last('hotkeys');
  assert.equal(slot,1);
  assert.deepEqual(keys,[scene.macros[0].key]);
  assert.deepEqual(scene.macros[0].bindings,[['in1',devices[0].key]]);
  assert.equal(model.mix.inputs[0].src,'Same mic');
  assert.equal(model.mix.inputs[0].src,model.mix.inputs[1].src);
  assert.notEqual(model.mix.inputs[0].target,model.mix.inputs[1].target);
  receive({type:'hotkeys',run,epoch,active:keys});
  const preview=compareRevisions(templates[0].data,templates[1].data);
  assert.deepEqual(preview.fields.map(f=>[f.field,f.before,f.after]),[['values',[-3],[-9]]]);
  assert.deepEqual(saveScene(model.mix,scene.title),scene);

  const surface=doc.createElement('div');
  body.append(surface);
  surface.innerHTML='<button data-action="arrange"></button><div class="graph-hint"></div>'+
    '<div class="viewport"><div><div class="board"><div class="nodes"></div></div></div></div>';
  const viewport=surface.querySelector('.viewport');
  const nodes=[...model.mix.inputs,...model.mix.buses.map(b=>({...b,kind:'bus'}))];
  board=model.graphTools({viewport,state:{},busy:()=>false,channelHandles:()=>[],session:{nodes}});
  const cable=doc.createElement('div');
  cable.dataset.path='in2:A2';
  viewport.querySelector('.board').append(cable);
  viewport.oncontextmenu({target:cable,button:2,clientX:350,clientY:200,preventDefault(){},stopPropagation(){}});
  const disconnect=doc.querySelector('[data-patch="disconnect"]');
  assert.ok(disconnect);
  fire(disconnect,'click');
  const cut=structuredClone(plan);
  cut.sends[3]=[0,0];
  assert.deepEqual(last('mix').plan,cut);
  receive({type:'hotkey',run,epoch,key:keys[0],serial:1,time:Date.now()});
  assert.equal(last('keyState').muted,true);
  cut.sends[0]=[0,0];
  assert.deepEqual(last('mix').plan,cut);
  const undo=()=>history.travel(model,model.past,model.future,studio.canTravel);
  assert.equal(undo(),'moved');
  studio.commit();
  const muted=structuredClone(plan);
  muted.sends[0]=[0,0];
  assert.deepEqual(last('mix').plan,muted);
  assert.deepEqual(model.mix.inputs.map(input=>input.mute),[true,false,false]);
  assert.equal(undo(),'none');
  assert.equal(model.mix.inputs[0].mute,true);
  const copy=structuredClone(scene);
  copy.inputs[0].mute=true;
  assert.deepEqual(saveScene(model.mix,scene.title),copy);

  // The toolbar uses ordinary mixer history even when the graph is open.
  model.patch('in2','bus.A2');
  assert.equal(model.mix.edges[3].enabled,false);
  assert.equal(undo(),'none');
  studio.action('stop-engine');
  receive({type:'engine',run,state:'stopped'});
  receive({type:'hotkey',run,epoch,key:keys[0],serial:2,time:Date.now()});
  assert.equal(last('keyState').serial,1);
  const available=new Map(devices.slice(1).map(d=>[d.key,d.title]));
  assert.equal(routingIssue(model.mix,available),'missingDevice');
  const inputs=structuredClone(model.mix.inputs);
  inputs[0].target=devices[5].key;
  const replacement=configure(model.mix,inputs,model.mix.buses);
  assert.equal(routingIssue(replacement,available),'');
  assert.equal(replacement.macros.length,0);
  assert.deepEqual(replacement.inputs.map(item=>item.mute),[true,false,false]);
  assert.equal(replacement.inputs[1].target,devices[1].key);
  assert.equal(replacement.edges[0].enabled,false);
});
