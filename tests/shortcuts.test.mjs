// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { createMacro, runMacro } from '../apps/studio/macros.mjs';
import { globalShortcuts } from '../apps/studio/shortcuts.mjs';
import { studioMix } from '../packages/routes/studio.mjs';

function studio() {
  const model = {mix:studioMix(4,2,true),inUse:true,live:false};
  const state = {run:1,phase:'running'};
  const sent = [], fired = [];
  const add = (i,key) => createMacro(model.mix,{
    request:'Strip['+i+'].Mute+=1',key,title:'Private button',global:true
  });
  model.mix.macros = [add(0,'Ctrl+F6')];
  const host = globalShortcuts({
    model,state,post:msg=>sent.push(msg),refresh(){},
    fire:button=>{ runMacro(model.mix,button); fired.push(button.key); host.sync(); }
  });
  const receive = (change={}) => host.receive({
    type:'hotkey',run:state.run,epoch:1,serial:1,key:'Ctrl+F6',time:Date.now(),...change
  });
  return {model,state,host,sent,fired,receive,add};
}

test('Opted-in buttons register only during an active local run with all targets present',()=>{
  const {model,state,host,sent} = studio();
  model.live = true;
  host.sync();
  model.live = false;
  state.phase = 'opening';
  host.sync();
  state.phase = 'running';
  const original = model.mix.inputs[0].target;
  model.mix.inputs[0].target = '';
  model.mix.macros[0].bindings[0][1] = '';
  host.sync();
  assert.equal(state.unassignedKeys,true);
  assert.equal(sent.length,0);
  model.mix.inputs[0].target = model.mix.macros[0].bindings[0][1] = original;
  host.sync();
  host.sync();
  assert.deepEqual(sent,[{action:'hotkeys',run:1,epoch:1,keys:['Ctrl+F6'],toggle:'Ctrl+F6',slot:1,muted:false}]);
  assert.equal(host.state('Ctrl+F6'),'waiting');
  model.mix.inputs[0].mute = true;
  host.sync();
  assert.deepEqual(sent.at(-1),{action:'keyState',run:1,epoch:1,muted:true});
});

test('Reject old runs, replaced endpoints, delayed events, unowned chords and stale acknowledgements',()=>{
  const {model,host,receive,sent,fired} = studio();
  host.sync();
  receive({type:'hotkeys',epoch:3,active:['Ctrl+F6']});
  receive();
  receive({type:'hotkeys',active:['Ctrl+F6']});
  for (const patch of [{epoch:2},{run:0},{key:'Ctrl+F7'},{time:Date.now()-9000},{serial:0}]) receive(patch);
  assert.equal(fired.length,0);
  receive();
  receive();
  assert.deepEqual(fired,['Ctrl+F6']);
  assert.deepEqual(sent.at(-1),{action:'keyState',run:1,epoch:1,serial:1,muted:true});
  model.mix.inputs[0].target = 'replaced';
  receive({serial:2});
  host.sync();
  assert.deepEqual(sent.at(-1).keys,[]);
  assert.equal(fired.length,1);
});

test('Tray toggle requires one unambiguous input and stays independent of keyboard conflicts',()=>{
  const {model,host,receive,sent,fired,add} = studio();
  host.sync();
  receive({type:'hotkeys',active:[]});
  assert.equal(host.state('Ctrl+F6'),'busy');
  receive();
  assert.equal(fired.length,0);
  receive({tray:true});
  assert.equal(fired.length,1);
  // A desktop can ask first, answer late and change its answer.
  host.retry();
  assert.equal(host.state('Ctrl+F6'),'waiting');
  receive({epoch:2,serial:2});
  assert.equal(fired.length,1);
  receive({epoch:2,serial:2,tray:true});
  assert.equal(fired.length,2);
  receive({type:'hotkeys',epoch:2,active:['Ctrl+F6']});
  assert.equal(host.state('Ctrl+F6'),'active');
  receive({type:'hotkeys',epoch:2,active:[]});
  assert.equal(host.state('Ctrl+F6'),'busy');
  receive({epoch:2,serial:3});
  assert.equal(fired.length,2);
  model.mix.macros.push(add(1,'Ctrl+F7'));
  host.sync();
  assert.equal(sent.at(-1).toggle,'');
  receive({type:'hotkeys',epoch:3,active:['Ctrl+F6','Ctrl+F7']});
  receive({epoch:3,serial:3,tray:true});
  assert.equal(fired.length,2);
  receive({epoch:3,serial:3});
  assert.equal(fired.length,3);
  host.edit(true);
  assert.deepEqual(sent.at(-1).keys,[]);
  host.edit(false);
  assert.deepEqual(sent.at(-1).keys,['Ctrl+F6','Ctrl+F7']);
});
