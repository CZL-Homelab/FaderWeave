// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { configure, loadScene, saveScene, studioMix, testMix } from '../packages/routes/studio.mjs';
import { cleanMacros, createMacro, isGlobalKey, isShortcut, macroFromRequests, macroKey, rebindMacros, runMacro } from '../apps/studio/macros.mjs';

test('Global shortcuts are a strict subset of window shortcuts', () => {
  for (let n = 1; n <= 13; n++) {
    assert.equal(isGlobalKey('Ctrl+F'+n),[2,3,6,7,8,9,10,11].includes(n));
    assert.equal(isGlobalKey('F'+n),false);
  }
  for (const suffix of '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ') {
    const key = 'Ctrl+Shift+' + suffix;
    assert.equal(isGlobalKey(key),isShortcut(key));
    assert.equal(isGlobalKey('Ctrl+' + suffix),false);
  }
  for (const key of [null,'','Num0','Ctrl+Shift+F6','Ctrl+Shift+Z','Alt+Shift+1','Ctrl+Shift+Q\n']) {
    assert.equal(isGlobalKey(key),false);
  }
});

test('Only explicit global opt-in on an eligible key survives a scene round trip', () => {
  const mix = studioMix();
  const request = 'Strip[0].Mute+=1;', key = 'Ctrl+Shift+M';
  const windowOnly = createMacro(mix,{key,request});
  assert.ok(!('global' in windowOnly));
  for (const global of [false,1,'true',null]) {
    assert.deepEqual(createMacro(mix,{key,request,global}),windowOnly);
  }
  for (const key of ['','F6','Ctrl+F12','Ctrl+M']) {
    assert.ok(!('global' in createMacro(mix,{key,request,global:true})));
  }
  const imported = macroFromRequests(mix,{key,global:true,on:'Strip[0].Mute=1',off:'Strip[0].Mute=0'});
  assert.deepEqual(imported,windowOnly);
  mix.macros = [createMacro(mix,{key,request,global:true})];
  const saved = saveScene(mix,'Test');
  assert.deepEqual(loadScene(saved).macros,[{...windowOnly,global:true}]);
  const trial = testMix(mix);
  assert.equal(trial.macros[0].global,true);
  runMacro(trial,trial.macros[0]);
  assert.equal(trial.inputs[0].mute,true);
  assert.equal(mix.inputs[0].mute,false);
  assert.throws(()=>runMacro(mix,trial.macros[0]));
  saved.macros[0].key = 'Ctrl+M';
  assert.ok(!('global' in loadScene(saved).macros[0]));
});

test('Numpad navigation with Num Lock off cannot fire a macro', () => {
  assert.equal(macroKey({code:'Numpad2',key:'ArrowDown'}),'');
  assert.equal(macroKey({code:'Numpad2',key:'2'}),'Num2');
});

test('A two-state button follows the current mute, including after manual changes', () => {
  const mix = studioMix();
  mix.inputs[1].mute = true;
  const pair = {on:'Strip[1].Mute = 1;', off:'strip(1).MUTE=0;\r\n', key:'Ctrl+F6'};
  const button = macroFromRequests(mix,{...pair,init:'Strip[1].Mute = 0;'});
  assert.equal(mix.inputs[1].mute,true);
  assert.equal(button.key,'Ctrl+F6');
  assert.equal(button.request,'Strip[1].MUTE+=1;');
  assert.deepEqual(button.bindings,[['in2','']]);
  runMacro(mix,button);
  assert.equal(mix.inputs[1].mute,false);
  mix.inputs[1].mute = true;
  runMacro(mix,button);
  assert.equal(mix.inputs[1].mute,false);
  runMacro(mix,button);
  assert.equal(mix.inputs[1].mute,true);
  assert.equal(mix.inputs[0].mute,false);
  for (const off of [pair.on,'Strip[0].Mute=0','Strip[1].Solo=0','Strip[1].Mute+=1',pair.off+'Bus[1].Mute=0']) {
    assert.throws(()=>macroFromRequests(mix,{...pair,off}));
  }
  assert.throws(()=>macroFromRequests(mix,{on:'Bus[0].Gain=1',off:'Bus[0].Gain=0'}));
  assert.equal(macroFromRequests(mix,{on:'Bus[0].Gain-=3;'}).key,'');
});

test('Grouped requests address sends by code and keep gain within the mixer range', () => {
  const mix = studioMix(3,2,false,'Standard');
  const button = createMacro(mix,{request: 'Strip[0].A1=1; Strip[1].B1+=1;\n' +
    'Strip[0].Solo=1; Bus[1].Mute+=1; Bus[0].Gain+=12; Strip[1].Gain-=45;'});
  const enabled = (i,j)=>mix.edges.find(edge=>edge.sourceNode === mix.inputs[i].id &&
    edge.destinationNode === mix.buses[j].id).enabled;
  runMacro(mix,button);
  assert.equal(enabled(0,0),true);
  assert.equal(enabled(1,1),true);
  assert.equal(enabled(0,1),false);
  assert.equal(mix.inputs[0].solo,true);
  assert.equal(mix.buses[1].mute,true);
  runMacro(mix,button);
  assert.equal(enabled(0,0),true);
  assert.equal(enabled(1,1),false);
  assert.equal(mix.buses[1].mute,false);
  assert.equal(mix.inputs[1].gain,-60);
  assert.equal(mix.buses[0].gain,12);
  runMacro(mix,createMacro(mix,{request:'Bus[0].Gain=-3.25;Bus[0].Gain+=0.5'}));
  assert.equal(mix.buses[0].gain,-2.75);
});

test('Every layout retains its last A/B sends through scene recall and first device assignment', () => {
  for (const [layout,n,a,b] of [['Standard',3,1,1],['Banana',5,3,2],['Potato',8,5,3]]) {
    const mix = studioMix(n,a+b,false,layout);
    const prefix = 'Strip['+(n-1)+'].';
    const request = prefix+'A'+a+'=1;'+prefix+'B'+b+'=1;';
    mix.macros = [createMacro(mix,{request})];
    const recalled = loadScene(saveScene(mix,'Test'));
    const inputs = structuredClone(recalled.inputs);
    inputs[n-1].target = 'i:'+'1'.repeat(64);
    const ready = configure(recalled,inputs,recalled.buses);
    runMacro(ready,ready.macros[0]);
    assert.deepEqual(ready.edges.filter(e=>e.enabled).map(e=>e.destinationNode),['bus.A'+a,'bus.B'+b]);
    inputs[n-1].target = 'i:'+'2'.repeat(64);
    assert.deepEqual(configure(ready,inputs,ready.buses).macros,[]);
  }
});

test('Malformed or stale commands never partially change a mix', () => {
  const mix = studioMix();
  const button = createMacro(mix,{request:'Strip[0].Mute=1;Strip[1].A1=1;'});
  for (const suffix of ['System.Execute("x");','Bus[1].Solo=1;','Bus[0].A1=1;','Strip[0].A9=1;',
    'Strip[0].Gain=12.1;', 'Strip[0].Gain+=-2;', 'Strip[0].Mute=2;', 'Strip[0].Mute-=1;',
    'Strip[9].Mute+=1;', 'Strip[0].Mute=1;'.repeat(5)]) {
    assert.throws(()=>runMacro(mix,{...button,request:button.request+suffix}));
  }
  mix.buses[0].target = 'o:'+'1'.repeat(64);
  assert.throws(()=>runMacro(mix,button));
  assert.equal(mix.inputs[0].mute,false);
  assert.ok(mix.edges.every(edge=>!edge.enabled));
  mix.inputs[0].local = false;
  assert.throws(()=>createMacro(mix,{request:'Strip[0].Mute+=1'}));
});

test('Only explicit first assignment binds buttons, replacing either endpoint drops its button', () => {
  const mix = studioMix();
  const send = createMacro(mix,{request:'Strip[0].A1=1;',key:'Ctrl+Q'});
  const solo = createMacro(mix,{request:'Strip[1].Solo+=1;'});
  mix.macros = [send,solo];
  const next = structuredClone(mix);
  next.inputs[0].target = 'i:'+'2'.repeat(64);
  next.buses[0].target = 'o:'+'1'.repeat(64);
  next.inputs[1].target = 'a:500:2000';
  assert.deepEqual(cleanMacros(next),[]);
  next.macros = rebindMacros(mix,next);
  assert.equal(next.macros.length,2);
  assert.deepEqual(cleanMacros(next,{forSave:true}),[next.macros[0]]);
  for (const prop of ['inputs','buses']) {
    const changed = structuredClone(next);
    changed[prop][0].target = '';
    assert.deepEqual(rebindMacros(next,changed),[next.macros[1]]);
  }
});

test('Scene loading strips stray fields, rejects stale or malformed entries and deduplicates keys', () => {
  const mix = studioMix();
  const value = createMacro(mix,{title:' \u0000Check\u202e ',key:'Ctrl+P',request:'Strip[0].Mute+=1'});
  assert.equal(value.title,'Check');
  mix.macros = [{...value,extra:true},value,null,{...value,bindings:[]},{...value,key:'F8'}];
  assert.deepEqual(cleanMacros(mix),[value]);
  mix.macros = Array(14).fill({...value,key:''});
  assert.equal(cleanMacros(mix).length,12);
});

test('Only exact supported chords trigger, leaving emergency stop and editing shortcuts free', () => {
  const chord = {ctrlKey:true,code:'F6'};
  for (const n of [2,3,6,7,8,9,10,11,12]) {
    assert.equal(isShortcut('Ctrl+F'+n),true);
    assert.equal(macroKey({...chord,code:'F'+n}),'Ctrl+F'+n);
  }
  for (const key of ['','Ctrl+F1','Ctrl+F4','Ctrl+F5','Ctrl+F13','Ctrl+Shift+F6',null]) {
    assert.equal(isShortcut(key),false);
  }
  assert.equal(macroKey({code:'F8'}),'');
  assert.equal(macroKey({code:'Numpad2'}),'Num2');
  assert.equal(macroKey({ctrlKey:true,shiftKey:true,code:'KeyA'}),'Ctrl+Shift+A');
  for (const flag of ['repeat','isComposing','defaultPrevented','altKey','shiftKey','metaKey']) {
    assert.equal(macroKey({...chord,[flag]:true}),'');
  }
  for (const code of ['KeyZ','KeyY','KeyS','Delete','Tab']) {
    assert.equal(macroKey({ctrlKey:true,code}),'');
  }
});
