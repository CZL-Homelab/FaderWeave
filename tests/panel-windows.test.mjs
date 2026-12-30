// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { desktopPanels } from '../apps/studio/panel-owner.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { interviewMix } from '../apps/studio/interview.mjs';
import { devicePicker } from '../apps/studio/devices.mjs';
import { createMacro, runMacro } from '../apps/studio/macros.mjs';
import { layoutEditor, quickCards } from '../apps/studio/panel-view.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, catalog, createNode, emptyGraph, makePreset, processorId, mixSnapshot } from '../packages/routes/workflow.mjs';

function setup(mix=interviewMix()) {
  const model={mix,inUse:true,lang:'en',t:key=>key};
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

// Exercise review, ticket confirmation and result against a two-entry memory
// catalog. No browser, native messages, shortcut registrations or devices.
function hardwarePads() {
  const mix=studioMix(2,2);
  const input='in1', output='bus.A1', send='in1:A1', other='in2:A2';
  const key=(id,digit)=>(id===input?'i:':'o:')+digit.repeat(64);
  for (const [i,item] of [...mix.inputs,...mix.buses].entries())
    item.target=(i<2?'i:':'o:')+String(i+1).repeat(64);
  for (const edge of mix.edges) edge.enabled=true;
  mix.macros=[createMacro(mix,{title:'Silence',key:'Ctrl+F6',request:'Strip[0].Mute=1;'})];
  assignRacks(mix,{[send]:makePreset('echo'),[output]:makePreset('room'),[other]:makePreset('echo')});
  const node=scope=>processorId(mix.racks[scope].nodes.find(n=>n.id==='n2'));
  const pads=setup(mix);
  const {model,state,deck}=pads;
  const events={}, panel={dataset:{},addEventListener:(type,fn)=>{events[type]=fn;},
    querySelector:()=>({lastChild:{},focus(){}}),
    querySelectorAll:selector=>selector==='.device-option'?list.map(d=>({textContent:d.title})):[]};
  let list,scan=0,posted;
  const picker=devicePicker({model,state,panel,recorder:{busy:()=>false},
    query:reply=>reply(list,++scan),revision:()=>1,post:data=>{posted=data;},
    show:form=>{panel.open=true;panel.dataset.form=form;},close:()=>{picker.cancel();panel.open=false;},
    changed:()=>deck.meters(null),render:deck.sync});
  function swap(id,digit) {
    const item=(id===input?model.mix.inputs:model.mix.buses)[0];
    const to=key(id,digit);
    list=[{key:item.target,title:'A'}];
    if (to!==item.target) list.push({key:to,title:'B'});
    picker.handle('pick-device',id);
    if (list.length>1) events.change({target:{name:'device-choice',value:1}});
    picker.handle('review-device');
    assert.equal(posted.action,'swapReview');
    const token={scan,run:state.run,ticket:scan+10};
    picker.receive({type:'swapReview',...token,why:''});
    picker.handle('confirm-device');
    assert.deepEqual(posted,{action:'swapCommit',...token});
    assert.equal(model.switching,id);
    return (why='')=>picker.receive({type:'swapResult',...token,why});
  }
  return {...pads,swap,picker,input,output,send,echo:node(send),room:node(output),independent:node(other)};
}

const jump=(id,field='param0')=>({panel:'locate',id,field});
const ids=pad=>pad.view().panel.cards.map(card=>card.id);

test('Pending hardware changes suspend only dependent FX on both pads and failure restores them',()=>{
  const {a,b,model,deck,located,input,output,echo,room,independent,swap}=hardwarePads();
  const [mic,peer]=model.mix.inputs;
  a.edit([[echo,'v2'],[room,'v0'],[input,'m'],[input,'g']]);
  b.edit([[echo,'v0'],[independent,'v1'],['in2','g'],['in2','m']]);
  const old=a.view().revision;
  const fail=swap(input,'5');
  a.send({...jump(echo,'param2'),revision:old});
  b.send(jump(echo));
  assert.equal(located.length,0);
  assert.deepEqual(ids(a),[null,room,input,input]);
  assert.deepEqual(ids(b),[null,independent,'in2','in2']);
  assert.equal(deck.pick(echo),false);
  assert.ok(!a.view().rows.some(row=>row.id===echo));
  for (const [lang,title] of [[0,'等待设备就绪'],[1,'Waiting for device']]) {
    const html=quickCards(a.view(),(...labels)=>labels[lang]);
    assert.ok(html.includes(title));
    assert.equal(html.match(/data-locate/g).length,1);
  }
  a.send(jump(room));
  b.send(jump(independent,'param1'));
  assert.deepEqual(located.map(([target,second])=>[target.id,target.index,second]),[[room,0,false],[independent,1,true]]);
  const gain=mic.gain;
  a.send({id:input,field:'gain',value:gain+1});
  a.send({id:input,field:'mute',value:true});
  a.send({id:input,field:'mute',value:false});
  assert.deepEqual([mic.gain,mic.mute],[gain,true]);
  b.send({id:'in2',field:'gain',value:peer.gain+1});
  b.send({id:'in2',field:'mute',value:true});
  assert.deepEqual([peer.gain,peer.mute],[gain+1,true]);
  b.send({panel:'edit'});
  assert.deepEqual([...new Set(b.view().panel.processors.map(p=>p.scope))].sort(),[output,'in2:A2'].sort());
  b.send({panel:'save',flow:'list',cards:[[echo,'v0']]});
  assert.equal(b.view().panelResult,false);
  b.send({panel:'cancel'});
  fail('deviceBusy');
  assert.deepEqual(ids(a),[echo,room,input,input]);
  assert.deepEqual(ids(b),[echo,independent,'in2','in2']);
  a.send({...jump(echo,'param2'),revision:old});
  assert.equal(a.view().reveal,'stale');
  a.send(jump(echo,'param2'));
  b.send(jump(echo));
  assert.equal(located.length,4);
  a.send({id:input,field:'gain',value:gain+1});
  assert.deepEqual([mic.gain,mic.mute],[gain+1,true]);
});

test('A round trip cannot revive saved cards, even offscreen, after undo or on the other pad',()=>{
  const {a,b,deck,model,storage,located,input,output,send,echo,room,independent,swap}=hardwarePads();
  const original=model.mix.buses[0].target;
  a.edit([[echo,'v0'],[room,'v0'],[independent,'v0'],[output,'g'],[send,'t']]);
  b.edit([[room,'v1'],[echo,'v2'],[input,'m']]);
  b.send({panel:'select',index:1});
  b.edit([[room,'v1'],[echo,'v1'],[independent,'v0']]);
  b.receive('off');
  const saved=[...storage.values()];
  const commit=swap(output,'5');
  assert.deepEqual(ids(a),[null,null,independent,output,send]);
  a.send(jump(echo)); a.send(jump(room));
  assert.equal(located.length,0);
  commit();
  assert.deepEqual(ids(a),[null,null,independent,null,null]);
  swap(output,'3')();
  assert.equal(model.mix.buses[0].target,original);
  model.mix=mixSnapshot(model.mix);
  deck.sync();
  b.receive('ready');
  assert.deepEqual(ids(a),[null,null,independent,null,null]);
  assert.deepEqual(ids(b),[null,null,independent]);
  b.send({panel:'select',index:0});
  assert.deepEqual(ids(b),[null,null,input]);
  a.send(jump(echo)); b.send(jump(room,'param1'));
  const gain=model.mix.buses[0].gain;
  a.send({id:output,field:'gain',value:gain+1});
  assert.equal(model.mix.buses[0].gain,gain);
  assert.equal(located.length,0);
  assert.deepEqual([...storage.values()],saved);
  a.edit([[echo,'v0'],[1,'v0'],[2,'v0'],[output,'g'],[4,'t']]);
  a.send(jump(echo));
  assert.equal(located.length,1);
  assert.deepEqual(ids(a),[echo,null,independent,output,null]);
  assert.deepEqual(ids(b),[null,null,input]);
  a.send({id:output,field:'gain',value:gain+1});
  assert.equal(model.mix.buses[0].gain,gain+1);
});

test('Input replacement preserves logical shortcuts and does not revoke a bus or an unrelated send',()=>{
  const {a,b,model,deck,input,echo,room,independent,swap}=hardwarePads();
  a.edit([[echo,'v1'],[input,'m'],[room,'v0']]);
  b.edit([[echo,'v0'],[independent,'v1']]);
  swap(input,'5')();
  assert.deepEqual(ids(a),[null,null,room]);
  const mix=model.mix;
  assert.equal(mix.macros[0].key,'Ctrl+F6');
  runMacro(mix,mix.macros[0]);
  assert.equal(mix.inputs[0].mute,true);
  swap(input,'1')();
  assert.deepEqual(ids(a),[null,null,room]);
  assert.deepEqual(ids(b),[null,independent]);
  a.send({id:input,field:'mute',value:false});
  assert.equal(mix.inputs[0].mute,true);
  a.send({panel:'select',index:-1});
  a.send({id:input,field:'mute',value:false});
  assert.equal(mix.inputs[0].mute,false);
  b.send(jump(independent,'param1'));
  assert.equal(b.view().reveal,'located');
  assert.ok(deck.pick(echo));
});

test('An open draft never falls back to a channel mute while a processor is unavailable',()=>{
  const {a,b,deck,echo,room,swap,input}=hardwarePads();
  b.edit([[echo,'v1'],[room,'v0']]);
  assert.ok(deck.pick(echo));
  const draft=layoutEditor(a.view().panel,new Set(),(zh,en)=>en);
  const render=()=>draft.render(a.view().rows,a.view().panel.processors);
  render();
  draft.choose(echo,'param2');
  const fail=swap(input,'5');
  assert.match(render(),/Original node unavailable/);
  assert.equal(draft.canAdd(),false);
  draft.change({dataset:{edit:'add'},closest:()=>null},'','');
  assert.deepEqual(draft.save().cards,[]);
  b.send({panel:'edit'});
  const other=layoutEditor(b.view().panel,new Set(),(zh,en)=>en);
  const refresh=()=>other.render(b.view().rows,b.view().panel.processors,b.view().panel.cards);
  assert.match(refresh(),/Waiting for device/);
  other.change({dataset:{edit:'later'},closest:()=>({dataset:{pos:0}})});
  fail('deviceBusy');
  assert.doesNotMatch(refresh(),/Waiting for device|Rebind in Edit/);
  assert.deepEqual(other.save().cards,[[1,'v0'],[0,'v1']]);
  b.send({panel:'save',...other.save()});
  assert.deepEqual(ids(b),[room,echo]);
  const restored=render();
  assert.ok(restored.includes('value="'+echo+'" selected'));
  assert.ok(restored.includes('value="param2" selected'));
  assert.equal(draft.canAdd(),true);
  const retry=swap(input,'5');
  render();
  draft.choose(room,'param0');
  assert.equal(draft.canAdd(),true);
  retry('rejected');
  assert.ok(render().includes('value="'+room+'" selected'));
});

test('Reconnecting the same port preserves cards. Stopping restores ordinary saved channel checks',()=>{
  const {a,b,state,model,deck,picker,input,echo,room,swap}=hardwarePads();
  a.edit([[echo,'v0'],[input,'m']]);
  b.edit([[room,'v0']]);
  const lost=()=>picker.receive({type:'portStatus',run:state.run,binding:state.binding??0,unavailable:1});
  lost();
  assert.deepEqual(ids(a),[null,input]);
  assert.deepEqual(ids(b),[room]);
  swap(input,'1')('deviceBusy');
  assert.deepEqual(ids(a),[null,input]);
  swap(input,'1')();
  assert.deepEqual(ids(a),[echo,input]);
  swap(input,'5')();
  a.edit([[echo,'v0'],[input,'m']]);
  lost();
  swap(input,'5')();
  assert.deepEqual(ids(a),[echo,input]);
  swap(input,'1')();
  swap(input,'5')();
  assert.deepEqual(ids(a),[null,null]);
  model.inUse=false;
  picker.ended(true);
  deck.sync();
  state.run++;
  model.inUse=true;
  deck.sync();
  a.send({panel:'select',index:0});
  assert.deepEqual(ids(a),[null,input]);
});

test('Every catalog parameter locates the original send or bus on recovery, in both languages',()=>{
  for (const [kind,spec] of Object.entries(catalog)) {
    if (!spec.params.length) continue;
    const {a,b,model,output,send,swap,located}=hardwarePads();
    const scopes=[send,output], racks={};
    for (const scope of scopes) {
      const graph=racks[scope]=emptyGraph();
      const node=createNode(graph,kind,100,100);
      graph.nodes.push(node);
      graph.links[0].from=node.id;
      graph.links.push({from:'src',to:node.id,port:0});
    }
    assignRacks(model.mix,racks);
    const ids=scopes.map(scope=>processorId(racks[scope].nodes[2]));
    const pads=[a,b];
    pads.forEach((pad,i)=>pad.edit(spec.params.map((_,index)=>[ids[i],'v'+index])));
    const cancel=swap(output,'5');
    pads.forEach((pad,i)=>pad.send(jump(ids[i])));
    assert.equal(located.length,0,kind);
    cancel('deviceBusy');
    pads.forEach((pad,i)=>{
      for (const [index,param] of spec.params.entries()) {
        for (const lang of [0,1]) {
          const html=quickCards(pad.view(),(...pair)=>pair[lang]);
          assert.ok(html.includes(spec.label[lang]+' · '+param.label[lang]),kind);
        }
        pad.send(jump(ids[i],'param'+index));
        assert.equal(pad.view().reveal,'located',kind);
        assert.deepEqual(located.at(-1),[{id:ids[i],scope:scopes[i],node:'n1',kind,index},!!i]);
      }
    });
  }
});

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

test('Canvas picks respect a locked or editing primary pad, including when hidden',()=>{
  const {a,b,deck,echo,input,room,located}=hardwarePads();
  a.edit([[echo,'v0']]);
  b.edit([[echo,'v0']]);
  a.send({panel:'lock',value:true});
  assert.equal(deck.pick(echo),false);
  assert.equal(deck.pick(input),false);
  a.send(jump(echo));
  assert.equal(a.view().reveal,'locked');
  a.receive('off');
  assert.equal(deck.pick(room),false);
  b.send(jump(echo));
  assert.equal(b.view().reveal,'located');
  assert.equal(located.length,1);
  a.receive('ready');
  assert.ok(a.view().panel.locked && !a.view().panel.editing);
  a.send({panel:'lock',value:false});
  assert.ok(deck.pick(echo));
  assert.equal(deck.pick(room),false);
  assert.equal(a.view().panel.pick,echo);
  assert.ok(!b.view().panel.editing);
});

test('Node mute overrides bypass on both pads, invalidates stale jumps and stays read-only',()=>{
  const {a,b,deck,model,send,echo}=hardwarePads();
  for (const pad of [a,b]) pad.edit([[echo,'v0'],[send,'f']]);
  a.send({panel:'lock',value:true});
  const update=graph=>{
    assignRacks(model.mix,{...model.mix.racks,[send]:graph});
    deck.sync();
  };
  const bypassed=editCanvas(model.mix.racks[send],'bypass',['n2']);
  update(bypassed);
  const old=[a,b].map(pad=>pad.view().revision);
  const muted=editCanvas(bypassed,'mute',['n2']);
  update(muted);
  for (const [index,pad] of [a,b].entries()) {
    const view=pad.view();
    assert.ok(view.revision>old[index]);
    assert.ok(view.panel.cards.every(c=>c.readOnly));
    assert.equal(view.rows.find(row=>row.id===echo).muted,true);
    assert.deepEqual(view.rows.find(row=>row.id===send).effects,{total:3,muted:1,bypassed:0,bypass:false});
    const en=quickCards(view,(zh,en)=>en);
    assert.match(en,/Node muted/);
    assert.match(en,/1 muted/);
    assert.doesNotMatch(en,/Bypassed/);
    assert.match(quickCards(view,zh=>zh),/节点静音/);
    pad.send({...jump(echo),revision:old[index]});
    assert.equal(pad.view().reveal,'stale');
  }
  const dry=editCanvas(muted,'chain');
  update(dry);
  assert.match(quickCards(a.view(),(zh,en)=>en),/Node muted/);
  assert.match(quickCards(a.view(),(zh,en)=>en),/Rack bypassed/);
  update(editCanvas(dry,'unlink',[],{to:'out'}));
  assert.match(quickCards(a.view(),(zh,en)=>en),/Output blocked/);
  assert.doesNotMatch(quickCards(a.view(),(zh,en)=>en),/Rack bypassed/);
  update(editCanvas(editCanvas(dry,'unmute',['n2']),'mute',['n3']));
  assert.match(quickCards(b.view(),zh=>zh),/输出阻断/);
  assert.ok(b.view().rows.find(row=>row.id===echo).blocked);
  update(editCanvas(muted,'unmute',['n2']));
  assert.match(quickCards(b.view(),zh=>zh),/节点旁通/);
  assert.ok(!b.view().rows.find(row=>row.id===echo).muted);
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
