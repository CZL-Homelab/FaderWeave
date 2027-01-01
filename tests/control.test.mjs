// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { controlLink, projection } from '../apps/studio/control.mjs';
import { interviewMix, returnsToSelf } from '../apps/studio/interview.mjs';
import { plan, studioMix } from '../packages/routes/studio.mjs';
import { trace } from '../packages/routes/mix.mjs';

test('Interview mix-minus excludes guest returns and never loops OBS',()=>{
  const mix = interviewMix();
  assert.equal(mix.probe,true);
  assert.equal(mix.macros,undefined);
  const feeds = ()=>mix.buses.map(bus=>trace(mix).filter(p=>p.open && p.bus===bus).map(p=>p.input.id.at(-1)).join(''));
  assert.deepEqual(feeds(),['12345','1235','135','125']);
  assert.deepEqual(returnsToSelf(mix),[]);
  const before = plan(mix);
  mix.inputs[1].mute = true;
  assert.deepEqual(feeds(),['1345','135','135','15']);
  assert.deepEqual(plan(mix).sends,before.sends.map((pair,i)=>i>=4 && i<=7 ? [0,0] : pair));
  for (const edge of mix.edges) edge.enabled = true;
  assert.deepEqual(returnsToSelf(mix).map(e=>e.id),['in2:A3','in3:A4','in4:A2','in4:A3','in4:A4']);
  assert.deepEqual(returnsToSelf(studioMix(5,4,true)),[]);
});

test('Dense sends, trace and pad agree after in-place gate and assignment changes',()=>{
  const mix = studioMix(8,8,true);
  for (const edge of mix.edges) edge.enabled = true;
  const model = {mix,inUse:true,lang:'en',t:key=>key};
  const check = expected=>{
    const paths = trace(mix);
    const sends = plan(mix).sends;
    const {rows} = projection(model,{phase:'running',run:1});
    assert.equal(paths.filter(path=>path.open).length,expected);
    assert.deepEqual(sends.map(pair=>pair.some(value=>value>0)),paths.map(path=>path.open));
    assert.equal(rows.length,[...mix.inputs,...mix.buses].filter(item=>item.target).length);
    for (const row of rows) {
      const active = paths.filter(path=>path.enabled && (row.input ? path.input : path.bus).id===row.id);
      assert.equal(row.total,active.length);
      assert.equal(row.open,active.filter(path=>path.open).length);
    }
  };
  check(64);
  mix.inputs[0].solo = true;
  mix.buses[0].mute = true;
  mix.edges[1].enabled = false;
  mix.edges[2].rackClosed = true;
  mix.buses[3].target = '';
  check(4);
  mix.inputs[0].mute = true;
  check(0);
  mix.inputs[0].target = '';
  check(7*6);
});

function setup() {
  const model={mix:interviewMix(),inUse:true,lang:'en',t:key=>key};
  const state={phase:'running',run:1};
  const log=[],actions=[];
  const link=controlLink({model,state,post:msg=>log.push(JSON.parse(msg.slice(5))),
    editing:()=>model.editing,apply:fn=>{actions.push(1);fn();}});
  const send = (overrides={})=>link.receive(JSON.stringify({
    revision:log.at(-1).revision,id:'in2',field:'mute',value:true,time:Date.now(),...overrides}));
  link.receive('ready');
  return {model,state,link,send,log,actions};
}

test('Pad reads only assigned mixer controls and clears on stop or observation',()=>{
  const {model,state,link,log} = setup();
  model.mix.inputs[0].src = 'private device';
  model.mix.inputs[0].target = 'private endpoint';
  model.mix.inputs[1].target = '';
  model.mix.macros = [{title:'private macro'}];
  link.sync();
  assert.equal(log.at(-1).rows.length,8);
  assert.doesNotMatch(JSON.stringify(log.at(-1)),/private|probe1|in2|target|path:|macro/);
  assert.deepEqual(Object.keys(log.at(-1).rows[0]),['id','tag','input','label','role','gain','mute','open','total']);
  model.live = true;
  assert.deepEqual(projection(model,state).rows,[]);
  model.live = false;
  state.phase='closing';
  link.sync();
  assert.equal(log.at(-1).mode,'idle');
  assert.deepEqual(log.at(-1).rows,[]);
});

test('Pad rejects replay, old runs, actions while editing, hidden controls and invalid requests',()=>{
  const {link,actions,state,model,log,send} = setup();
  const original = log.at(-1).revision;
  link.receive('ready');
  assert.equal(log.at(-1).revision,original);
  for (const message of ['null','{','ready'.repeat(99)]) link.receive(message);
  for (const bad of [{id:'in0'},{value:1},{field:'gain',value:13},{field:'gain',value:-30},
    {field:'gain',value:-5.3},{action:'start'},{field:'solo'},{field:'__proto__'},{time:0},
    {time:Date.now()+5000},{revision:original+1}]) send(bad);
  model.editing = true;
  send();
  model.editing = false;
  state.run++;
  link.sync();
  send({revision:original});
  assert.equal(actions.length,0);
  const revision = log.at(-1).revision;
  send();
  send({revision});
  send({revision,value:false});
  assert.equal(model.mix.inputs[1].mute,true);
  assert.equal(actions.length,1);
  send({field:'gain',value:-5});
  assert.equal(model.mix.inputs[1].gain,-5);
  send({field:'gain',value:-6,id:'bus.A1'});
  assert.equal(actions.length,2);
  link.receive('off');
  send({value:false});
  assert.equal(actions.length,2);
  link.receive('ready');
  send({revision,value:false});
  assert.equal(actions.length,2);
  model.inUse = false;
  send({value:false});
  assert.equal(actions.length,2);
});

test('Pad applies typed gain-set jumps and rejects out-of-range, no-op and stale views',()=>{
  const {model,link,send,actions} = setup();
  const item = model.mix.inputs[1];
  assert.equal(item.gain,-6);
  // Step first with the ±1 'gain' path, then jump with 'gain-set'.
  send({field:'gain',value:-5});
  assert.equal(item.gain,-5);
  assert.equal(actions.length,1);
  send({field:'gain-set',value:2});
  assert.equal(item.gain,2);
  assert.equal(actions.length,2);
  send({field:'gain-set',value:12});
  assert.equal(item.gain,12);
  assert.equal(actions.length,3);
  // Out of range, no-op and non-numeric values change nothing.
  for (const value of [13,-61,12,null]) send({field:'gain-set',value});
  assert.equal(item.gain,12);
  assert.equal(actions.length,3);
  // A view whose published gain no longer matches the item is stale:
  // mutate the item without a sync, then a typed jump must be refused.
  item.gain = -5;
  send({field:'gain-set',value:2});
  assert.equal(item.gain,-5);
  assert.equal(actions.length,3);
  // The next accepted jump uses the refreshed view.
  send({field:'gain-set',value:2});
  assert.equal(item.gain,2);
  assert.equal(actions.length,4);
  link.receive('off');
  send({field:'gain-set',value:0});
  assert.equal(actions.length,4);
});

test('Typed gain-set -7.5 writes exactly once and leaves mute and other rows untouched',()=>{
  const {model,link,send,actions} = setup();
  const target = model.mix.inputs[1]; // in2, starts at -6
  const others = model.mix.inputs.filter(item=>item !== target);
  const before = others.map(item=>({gain:item.gain,mute:item.mute}));
  const busBefore = model.mix.buses.map(bus=>({gain:bus.gain,mute:bus.mute}));
  send({field:'gain-set',value:-7.5});
  assert.equal(target.gain,-7.5);
  assert.equal(target.mute,false);
  assert.equal(actions.length,1);
  assert.deepEqual(others.map(item=>({gain:item.gain,mute:item.mute})),before);
  assert.deepEqual(model.mix.buses.map(bus=>({gain:bus.gain,mute:bus.mute})),busBefore);
  // Re-sending the same absolute value is a no-op, not a second edit.
  send({field:'gain-set',value:-7.5});
  assert.equal(actions.length,1);
});

test('Pad reports only bounded peaks while attached, with a stale-frame reset',()=>{
  const {link,log} = setup();
  link.meters({in2:{l:-30,r:-18}});
  assert.deepEqual(log.at(-1).peaks,[null,-18,null,null,null,null,null,null,null]);
  link.meters(null);
  assert.ok(log.at(-1).peaks.every(x=>x===null));
  link.receive('off');
  link.meters(null);
  assert.equal(log.length,3);
});
