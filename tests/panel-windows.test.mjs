// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { desktopPanels } from '../apps/studio/panel-owner.mjs';
import { interviewMix } from '../apps/studio/interview.mjs';
import { assignRacks, makePreset, processorId } from '../packages/routes/workflow.mjs';

function setup() {
  const model={mix:interviewMix(),inUse:true,lang:'en',t:key=>key};
  const state={phase:'running',run:1};
  const packets=[[],[]], storage=new Map(), loads=[], watch=[true,true], located=[];
  const deck=desktopPanels({model,state,editing:()=>false,apply:fn=>{fn();deck.sync();},
    storage:{getItem:key=>storage.get(key),setItem:(key,value)=>storage.set(key,value)},
    locate:(target,extra)=>{located.push([target,extra]); return 'located';},
    post:data=>{
      if (typeof data!=='string') {
        assert.equal(data.action,'panelLoad');
        loads.push([data.run,data.enabled]);
        return;
      }
      const i=Number(data.startsWith('deck2'));
      if (data.includes('-watch:')) watch[i]=data.endsWith(':on');
      else packets[i].push(JSON.parse(data.slice(data.indexOf(':')+1)));
    }});
  function pad(i) {
    const receive=message=>deck.receive(message,!!i);
    const view=()=>packets[i].findLast(msg=>msg.type==='view');
    const send=body=>receive(JSON.stringify({revision:view().revision,...body,time:Date.now()}));
    const edit=cards=>{
      send({panel:'edit'});
      assert.equal(view().panel.editing,true);
      send({panel:'save',flow:'list',cards});
      assert.equal(view().panelResult,true);
    };
    return {receive,view,send,edit,meters:()=>packets[i].filter(msg=>msg.type==='meters')};
  }
  const a=pad(0),b=pad(1);
  a.receive('ready');
  a.send({panel:'select',index:0});
  assert.deepEqual(packets[1],[]);
  b.receive('ready');
  return {a,b,deck,state,model,storage,watch,loads,located};
}

test('Each window owns its layout, drafts, lock and revision, even for the same channel',()=>{
  const {a,b,deck,model,storage}=setup();
  const command={id:'in2',field:'mute',value:true};
  a.edit([['in2','m']]);
  assert.equal(b.view().panel.cards.length,0);
  b.edit([['in2','m'],['in1','p']]);
  assert.equal(storage.size,2);
  assert.notEqual(a.view().revision,b.view().revision);
  a.send({...command,revision:b.view().revision});
  assert.equal(model.mix.inputs[1].mute,false);
  a.send({panel:'lock',value:true});
  a.send(command);
  assert.equal(model.mix.inputs[1].mute,false);
  b.send(command);
  assert.equal(model.mix.inputs[1].mute,true);
  assert.ok(a.view().panel.locked && a.view().rows[0].mute);
  b.send({panel:'edit'});
  a.send({panel:'lock',value:false});
  a.send({...command,value:false});
  assert.equal(b.view().panel.editing,true);
  b.send({panel:'cancel'});
  const stale=b.view().revision;
  b.receive('off');
  b.receive('ready');
  b.send({...command,revision:stale});
  assert.equal(model.mix.inputs[1].mute,false);
  assert.equal(b.view().panel.cards.length,2);
  a.send({panel:'select',index:2});
  assert.equal(b.view().panel.index,0);
  deck.sync();
  assert.equal(a.view().panel.cards.length,0);
});

test('A saved effect may only be located by its current owner and never after replacement',()=>{
  const {a,b,model,located}=setup();
  const graph=makePreset('sixband'), scope='bus.A1';
  assignRacks(model.mix,{[scope]:graph});
  const id=processorId(graph.nodes.find(node=>node.id==='n3'));
  const jump={panel:'locate',id,field:'param0'};
  b.edit([[id,'v0']]);
  a.send(jump);
  assert.equal(a.view().reveal,'stale');
  b.send(jump);
  assert.deepEqual(located,[[{id,node:'n3',scope,kind:'eq',index:0},true]]);
  assignRacks(model.mix,{[scope]:makePreset('sixband')});
  b.send(jump);
  assert.equal(b.view().reveal,'stale');
  assert.equal(located.length,1);
});

test('Only local saves can use the longer envelope. A caption cannot authorize a control',()=>{
  const {a,b,model,storage}=setup();
  const cards=[...model.mix.inputs,...model.mix.buses].slice(0,8).map(({id})=>[id,'M',['Example Name','l']]);
  a.send({panel:'edit'});
  const saved=JSON.stringify({panel:'save',cards,flow:'row',revision:a.view().revision,time:Date.now()});
  assert.ok(saved.length>256 && saved.length<=512);
  a.receive(saved.padEnd(513));
  assert.equal(storage.size,0);
  a.receive(saved);
  assert.equal(a.view().panelResult,true);
  assert.equal(a.view().panel.cards.length,8);
  assert.ok(a.view().panel.cards.every(c=>c.readOnly && c.look[0]==='Example Name'));
  assert.deepEqual(b.view().panel.cards,[]);
  a.send({id:'in1',field:'mute',value:true});
  assert.equal(model.mix.inputs[0].mute,false);
  const lock=JSON.stringify({panel:'lock',value:true,time:Date.now(),revision:a.view().revision});
  a.receive(lock.padEnd(257));
  a.receive(('{"panel":"save",'+lock.slice(1)).padEnd(257));
  assert.equal(a.view().panel.locked,false);
  assert.equal(a.view().panel.cards.length,8);
});

test('Two pads share one timing subscription. Hidden windows and settings receive no frames',t=>{
  const {a,b,deck,state,loads,watch}=setup();
  let now=0;
  t.mock.method(performance,'now',()=>now);
  const run=step=>{
    const before=[a.meters().length,b.meters().length];
    for(let i=0;i<10000/step;i++) {
      now+=step;
      deck.meters({in1:{l:-10-i%3,r:-20}},i%100);
    }
    return [a.meters().length-before[0],b.meters().length-before[1]];
  };
  a.edit([['in1','m']]);
  assert.deepEqual(watch,[false,false]);
  assert.deepEqual(run(40),[0,0]);
  a.edit([['studio','u']]);
  b.edit([['studio','u'],['in1','s']]);
  assert.deepEqual(loads,[[1,true]]);
  assert.deepEqual(run(40),[84,84]);
  assert.deepEqual(a.meters().at(-1).peaks,[49]);
  assert.deepEqual(b.meters().at(-1).peaks,[49,[-10,-20]]);
  a.receive('off');
  assert.deepEqual(run(125),[0,80]);
  assert.deepEqual(loads,[[1,true]]);
  b.receive('off');
  assert.deepEqual(run(125),[0,0]);
  assert.deepEqual(loads,[[1,true],[1,false]]);
  b.receive('ready');
  assert.deepEqual(run(125),[0,80]);
  a.receive('ready');
  state.phase='idle';
  deck.sync();
  assert.deepEqual(loads,[[1,true],[1,false],[1,true],[1,false]]);
  assert.deepEqual(run(40),[0,0]);
});
