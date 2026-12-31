// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic Studio workspace. Run the production wire and frame gestures,
// graph copies and both kinds of history without a host or audio session.
import assert from 'node:assert/strict';
import test from 'node:test';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, createNode, emptyGraph, mixSnapshot, rackPlan } from '../packages/routes/workflow.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';
import { beginVisual } from '../apps/studio/canvas-journal.mjs';
import { defaultWidth } from '../apps/studio/canvas-sizing.mjs';
import { appearance, canvasWires } from '../apps/studio/canvas-wires.mjs';
import { graphTools } from '../apps/studio/graph-tools.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

const scope='in1:A1',peer='in1:A2';
const event=(x,y,mods)=>({clientX:x,clientY:y,...mods});
const position=knots=>knots.map(({x,y})=>[x,y]);

function scene(t) {
  const dom=createDom(),workspace={},layout=canvasLayout(),history=canvasHistory();
  const model={mix:studioMix(1,2)},past=[],future=[],reads=[];
  const graph=emptyGraph();
  for (const kind of ['gain','highpass','mix','gain','gain']) graph.nodes.push(createNode(graph,kind,0,0));
  graph.links=[['src','n1'],['n1','n2'],['n2','n3'],['n2','n4'],['n3','out']].map(([from,to])=>({from,to,port:0}));
  assignRacks(model.mix,{[scope]:graph});
  const create=dom.doc.createElement,svg=dom.doc.createElementNS;
  dom.doc.createElement=tag=>Object.assign(create(tag),{
    toggleAttribute(name,on) { if (on) this.setAttribute(name,''); else this.removeAttribute(name); }
  });
  // The selection toolbar also measures handles created after a branch.
  dom.doc.createElementNS=(ns,tag)=>Object.assign(svg(ns,tag),{
    getClientRects() { return [this.getBoundingClientRect()]; }
  });
  function add(parent,cls) {
    const el=dom.doc.createElement('div');
    el.className=cls;
    Object.assign(el.style,{width:'1100px',height:'720px'});
    parent.append(el);
    return el;
  }
  const viewport=add(dom.body,'viewport'),board=add(viewport,'board');
  let wires,frames,visual,layer;
  const record=(layout,before,after,attach)=>{
    if (attach) return history.attach(past.at(-1),layout,before,after);
    const entry=mixSnapshot(model.mix);
    history.markLayout(entry,layout,before,after);
    past.push(entry);
    future.length=0;
  };
  function dispose() {
    frames?.dispose();
    wires?.dispose();
    layer?.remove();
  }
  t.after(()=>{ dispose(); dom.uninstall(); });
  function mount({zh=false,omitOutput=false}={}) {
    dispose();
    const racks=new Map(Object.entries(model.mix.racks));
    visual=appearance(workspace,racks);
    layer=dom.doc.createElementNS(dom.doc.svgNamespace,'svg');
    board.append(layer);
    const links=[];
    for (const [rack,g] of racks) for (const link of g.links) {
      if (omitOutput && link.to==='out') continue;
      const group=dom.doc.createElementNS(layer.namespaceURI,'g');
      group.classList.add('fx-arc','wire');
      Object.assign(group.dataset,{scope:rack,...link});
      group.innerHTML='<path class="line"/><path class="hit"/><path class="under"/>';
      layer.append(group);
      links.push({scope:rack,link,group});
    }
    const anchor=(rack,id,out,port)=>{
      reads.push([rack,id,out,port]);
      return {x:out?100:900,y:200};
    };
    wires=canvasWires({board,layer,visual,links,zh,anchor,selectKnot:handle=>frames.select([handle]),beginBend(){
      const end=beginVisual(layout,[visual.bends]);
      return ()=>end(record);
    }});
    wires.redraw();
    frames=canvasFrames({board,viewport,layout,visual,zh,recordLayout:record,
      reroutes:wires.reroutes,channelHandles:()=>[],channelPositions:new Map(),
      navigation:{mode:'standard',guides:false},editable:()=>true,change:wires.redraw,
      action:()=>assert.fail('geometry must not issue a graph command')});
    frames.refresh();
  }
  mount();
  function travel(from,to) {
    if (!history.travelLayout(from,to,true)) assert.equal(history.travel(model,from,to,()=>true),'moved');
    mount();
  }
  const arc=(to,port=0,rack=scope)=>layer.querySelector('[data-scope="'+rack+'"][data-to="'+to+'"][data-port="'+port+'"]');
  const knot=(to,index=0,port=0,rack)=>arc(to,port,rack).querySelectorAll('.fx-knot')[index];
  const key=(to,port=0,rack=scope)=>visual.wire(rack,model.mix.racks[rack].links.find(l=>l.to===to && l.port===port));
  const points=(...args)=>workspace.bends.get(key(...args)) ?? [];
  function grab(to,index=0,port=0,part='input') {
    const socket=arc(to,port).querySelectorAll('[data-socket="'+part+'"]')[index];
    const g=wires.grab(arc(to,port),socket);
    assert.equal(wires.current(g),true);
    return g;
  }
  function edit(racks,g,to,port,rack=scope) {
    const before=mixSnapshot(model.mix);
    assignRacks(model.mix,racks);
    assert.equal(history.mark(before,model.mix),true);
    past.push(before);
    future.length=0;
    mount();
    if (!g) return;
    const end=beginVisual(layout,[visual.bends]);
    wires.inherit(g,rack,to,port);
    end(record,true);
  }
  function branch(index=0,to='n3',port=1) {
    const g=grab('n3',index,0,'output');
    const next=editCanvas(model.mix.racks[scope],'link',[],{from:'n2',to,port});
    edit({...model.mix.racks,[scope]:next},g,to,port);
  }
  return {dom,board,viewport,workspace,layout,model,past,reads,mount,arc,knot,grab,key,points,edit,branch,
    get wires(){return wires;},get graph(){return model.mix.racks[scope];},
    bend:(x,port=0,to='n3')=>wires.bend(arc(to,port),event(x,200)),
    undo:()=>travel(past,future),redo:()=>travel(future,past)};
}

function drag(el,x,y,end='pointerup') {
  // These unscaled scenes can grab a different knot after a split or undo.
  fire(el,'pointerdown',event(+el.getAttribute('cx'),+el.getAttribute('cy')));
  fire(el,'pointermove',event(x,y));
  fire(el,end,event(x,y));
  assert.equal(el.hasPointerCapture(1),false);
}

test('plain click selects one shared reroute on both wires',t=>{
  const s=scene(t);
  s.bend(300);
  s.branch();
  const el=s.knot('n3',0,1);
  fire(el,'pointerdown',event(300,200));
  assert.equal(s.board.querySelectorAll('.fx-knot.canvas-selected').length,0);
  fire(el,'pointerup',event(300,200));
  assert.equal(s.board.querySelectorAll('.fx-knot.canvas-selected').length,2);
  assert.equal(s.board.querySelectorAll('.wire.knot-selected').length,2);
  assert.equal(s.dom.body.querySelector('.fx-toolbox-count').textContent,'1');
  assert.equal(s.past.length,2);
  fire(s.viewport,'keydown',{key:'Delete'});
  assert.equal(s.workspace.bends.size,0);
  assert.equal(s.past.length,3);
  s.undo();
  assert.equal(s.grab('n3').members.length,2);
});

test('a completed Studio reroute drag replaces the selected card before Delete',t=>{
  const dom=createDom(),mix=studioMix(1,1),state={};
  let view,edits=0;
  t.after(()=>{ view?.dispose(); dom.uninstall(); });
  assignRacks(mix,{[scope]:editCanvas(emptyGraph(),'add',[],{kind:'gain'})});
  const visual=appearance(state,new Map(Object.entries(mix.racks)));
  const key=visual.wire(scope,mix.racks[scope].links[0]);
  visual.bends.set(key,[{x:300,y:200}]);
  const model={mix,positions:new Map(),past:[],lang:'en',recordLayout(){ edits++; }};
  const tools=graphTools({model,apply:()=>assert.fail('Delete must leave the processor in place')});
  dom.body.innerHTML='<button data-action="arrange"></button><div class="graph-hint"></div>'+
    '<div class="viewport"><div><div class="board"><div class="nodes"></div></div></div></div>';
  const viewport=dom.doc.querySelector('.viewport'),board=dom.doc.querySelector('.board');
  Object.assign(board.style,{width:'1800px',height:'900px'});
  view=tools.mount({viewport,state,busy:()=>false,channelHandles:()=>[],session:{nodes:[...mix.inputs,...mix.buses]}});
  // The shim has no stylesheet. Frames skip zero-width cards during place().
  const card=board.querySelector('.fx-card');
  card.style.width=defaultWidth+'px';
  view.place([],{in1:{x:20,y:200,w:100,h:70},'bus.A1':{x:1420,y:200,w:100,h:70}},1800,900,1800,900);
  const el=board.querySelector('.fx-knot');
  el.getClientRects=()=>[el.getBoundingClientRect()];
  fire(card,'focusin');
  assert.ok(card.classList.contains('fx-selected'));
  model.live=true;
  fire(el,'pointerdown',event(300,200));
  fire(el,'pointerup',event(300,200));
  assert.ok(card.classList.contains('fx-selected'));
  model.live=false;
  fire(el,'pointerdown',event(300,200));
  fire(el,'pointermove',event(330,250));
  fire(viewport,'keydown',{key:'Delete'});
  fire(viewport,'keydown',{key:'Escape'});
  fire(el,'pointerup',event(330,250));
  assert.ok(card.classList.contains('fx-selected'));
  assert.deepEqual(position(visual.bends.get(key)),[[300,200]]);
  assert.equal(edits,0);
  drag(el,330,250);
  assert.equal(card.classList.contains('fx-selected'),false);
  assert.ok(el.classList.contains('canvas-selected'));
  assert.deepEqual(position(visual.bends.get(key)),[[330,250]]);
  assert.equal(edits,1);
  fire(viewport,'keydown',{key:'Delete'});
  assert.equal(visual.bends.size,0);
  assert.equal(edits,2);
});

test('modified and cancelled reroute gestures keep the previous selection',t=>{
  const s=scene(t);
  s.bend(300);
  s.bend(520);
  const win=new EventTarget();
  s.dom.win.addEventListener=win.addEventListener.bind(win);
  s.dom.win.removeEventListener=win.removeEventListener.bind(win);
  s.mount();
  const first=s.knot('n3'),next=s.knot('n3',1);
  const selected=()=>s.board.querySelectorAll('.fx-knot.canvas-selected').map(el=>el.dataset.index);
  for (const el of [first,next,next]) {
    fire(el,'pointerdown',event(+el.getAttribute('cx'),200,{metaKey:true}));
    fire(el,'pointerup',event(+el.getAttribute('cx'),200));
  }
  assert.deepEqual(selected(),['0']);
  for (const el of [next,...s.arc('n3').querySelectorAll('.fx-socket')]) {
    fire(el,'pointerdown',event(520,200,{shiftKey:el===next}));
    assert.equal(s.wires.busy(),false);
    fire(el,'pointerup',event(540,240));
    assert.deepEqual(selected(),['0']);
  }
  for (const end of ['pointercancel','lostpointercapture','blur']) {
    fire(next,'pointerdown',event(520,200));
    fire(next,'pointermove',event(540,240));
    assert.deepEqual(selected(),['0']);
    if (end==='blur') win.dispatchEvent(new Event('blur'));
    else fire(next,end,event(540,240));
    fire(next,'pointerup',event(540,240));
    assert.deepEqual(selected(),['0']);
    assert.deepEqual(position(s.points('n3')),[[300,200],[520,200]]);
  }
  assert.equal(s.past.length,2);
});

test('off-center reroute clicks and small drift leave shared geometry untouched',t=>{
  const s=scene(t);
  s.bend(300);
  s.branch();
  const el=s.knot('n3',0,1),grab=s.grab('n3');
  let changes=0;
  s.wires.subscribe(()=>changes++);
  s.dom.resetCounts();
  fire(el,'pointerdown',event(304,197));
  fire(el,'pointerup',event(304,197));
  assert.ok(s.wires.current(grab));
  for (const end of ['pointerup','pointercancel','lostpointercapture']) {
    fire(el,'pointerdown',event(304,197));
    fire(el,'pointermove',event(307,199));
    fire(el,end,event(307,199));
    assert.equal(s.wires.busy(),false);
    assert.equal(el.hasPointerCapture(1),false);
    assert.ok(s.wires.current(grab));
  }
  assert.equal(changes,0);
  assert.equal(s.dom.count.dWrites,0);
  assert.equal(s.past.length,2);

  // A coalesced drag may first cross the threshold on the release itself.
  fire(el,'pointerdown',event(304,197));
  fire(el,'pointerup',event(308,197));
  for (const port of [0,1]) assert.deepEqual(position(s.points('n3',port)),[[304,200]]);
  assert.equal(s.past.length,3);
});

test('losing primary selects a shared reroute and ends any drag at its last held point',t=>{
  const s=scene(t);
  s.bend(300);
  s.branch();
  const el=s.knot('n3'),hover=event(401,251,{button:-1,buttons:0});
  fire(el,'pointerdown',event(300,200));
  fire(el,'pointermove',hover);
  assert.equal(s.board.querySelectorAll('.fx-knot.canvas-selected').length,2);
  assert.equal(s.past.length,2);
  fire(el,'pointerdown',event(300,200));
  fire(el,'pointermove',event(1080,217,{buttons:3}));
  fire(el,'pointermove',event(401,251,{button:0,buttons:2}));
  assert.equal(s.wires.busy(),false);
  assert.equal(el.hasPointerCapture(1),false);
  fire(el,'pointermove',hover);
  fire(el,'pointerup',event(401,251,{button:2,buttons:0}));
  s.dom.pumpFrames();
  assert.equal(s.viewport.scrollLeft,0);
  for (const port of [0,1]) assert.deepEqual(position(s.points('n3',port)),[[1080,217]]);
  assert.equal(s.past.length,3);
});

test('a shared reroute starts at four CSS pixels and keeps its grab offset through zoom and pan',t=>{
  const s=scene(t);
  s.bend(300);
  s.branch();
  const el=s.knot('n3',0,1);
  const xy=()=>[0,1].map(port=>position(s.points('n3',port))[0]);
  // At 75% zoom the center is (265,180). Keep the fractional grab offset
  // until the final position is rounded, even when the board scrolls.
  s.board._rect={left:40,top:30,width:825,height:540};
  fire(el,'pointerdown',event(266,178));
  fire(el,'pointermove',event(269,178));
  assert.deepEqual(xy(),[[300,200],[300,200]]);
  fire(el,'pointermove',event(270,178));
  assert.deepEqual(xy(),[[305,200],[305,200]]);
  s.board._rect.left-=6;
  s.board._rect.top+=3;
  fire(el,'pointerup',event(270,178));
  assert.deepEqual(xy(),[[313,196],[313,196]]);
  assert.equal(s.past.length,3);
  s.undo();
  assert.deepEqual(xy(),[[300,200],[300,200]]);
  s.redo();
  assert.deepEqual(xy(),[[313,196],[313,196]]);
});

test('a clamped reroute can return inside the threshold and release without an edit',t=>{
  const s=scene(t);
  s.bend(300);
  s.branch();
  const el=s.knot('n3'),grab=s.grab('n3');
  fire(el,'pointerdown',event(304,197));
  fire(el,'pointermove',event(1120,-20));
  assert.deepEqual(position(s.points('n3',1)),[[1100,0]]);
  fire(el,'pointermove',event(306,198));
  assert.deepEqual(position(s.points('n3',1)),[[302,201]]);
  fire(el,'pointerup',event(304,197));
  assert.ok(s.wires.current(grab));
  assert.equal(s.past.length,2);
});

test('only a committed branch shares its prefix, with per-arc sockets and one attached undo',t=>{
  const s=scene(t);
  s.bend(300);
  s.bend(520);
  s.bend(300,0,'n4'); // Legacy {x,y}, same source and same coordinates.
  const before=structuredClone(s.workspace.bends);
  s.branch();
  const shared=structuredClone(s.workspace.bends);
  assert.equal(s.past.length,4);
  assert.equal(s.board.querySelectorAll('.fx-shared').length,2);
  assert.equal(s.board.querySelectorAll('.fx-shared .fx-socket').length,4);
  assert.equal(s.board.querySelectorAll('.fx-shared .fx-knot').length,2);
  assert.match(s.knot('n3').textContent,/shared reroute.*2 links/);
  assert.match(s.arc('n3',1).querySelector('[data-socket=input]').textContent,/all 2 links/);
  assert.equal(s.grab('n4').members,undefined);
  assert.equal(s.grab('n3',1).members,undefined);
  assert.equal(s.wires.reroutes().length,3);
  s.model.mix.inputs[0].mute=true;
  s.undo();
  assert.deepEqual(s.workspace.bends,before);
  assert.equal(s.arc('n3',1),null);
  assert.equal(s.board.querySelector('.fx-shared'),null);
  s.redo();
  assert.deepEqual(s.workspace.bends,shared);
  assert.ok(s.model.mix.inputs[0].mute);
  s.mount({zh:true});
  assert.match(s.knot('n3').textContent,/共享转接点.*2 条连线/);
  assert.match(s.arc('n3').querySelector('[data-socket=input]').textContent,/2 条连线更换来源/);
  assert.match(s.arc('n3').querySelector('[data-socket=output]').textContent,/保留原有 2 条连线/);
  const mix=structuredClone(s.model.mix),plan=rackPlan(s.model.mix);
  const grabbed=s.grab('n3',0,1);
  for (const end of ['lostpointercapture','pointercancel']) {
    drag(s.knot('n3',0,1),330,252,end);
    assert.deepEqual(s.workspace.bends,shared);
    assert.equal(s.past.length,4);
    assert.ok(s.wires.current(grabbed));
  }
  const el=s.knot('n3',0,1);
  fire(el,'pointerdown',event(300,200));
  s.dom.resetCounts();
  s.reads.length=0;
  fire(el,'pointermove',event(330,252));
  assert.equal(s.dom.count.dWrites,6,'three paths per affected wire');
  assert.equal(s.reads.length,3,'one source and two input ports');
  fire(el,'pointerup',event(330,252));
  assert.equal(s.wires.current(grabbed),false);
  assert.deepEqual(position(s.points('n3')),[[330,252],[520,200]]);
  assert.deepEqual(position(s.points('n3',1)),[[330,252]]);
  assert.deepEqual(s.points('n4'),[{x:300,y:200}]);
  assert.equal(s.past.length,5);
  s.undo();
  assert.deepEqual(s.workspace.bends,shared);
  s.redo();
  drag(s.knot('n4'),400,330);
  assert.deepEqual(position(s.points('n3',1)),[[330,252]]);
  assert.deepEqual(s.points('n4'),[{x:400,y:330}]);
  assert.deepEqual(s.model.mix,mix);
  assert.deepEqual(rackPlan(s.model.mix),plan);
});

test('nested splits derive exact members and migrate only the downstream subchain, including Mix B',t=>{
  const s=scene(t);
  for (const x of [220,420,660]) s.bend(x);
  s.branch(1);
  s.bend(710,1);
  s.branch(0,'n5',0);
  const first=s.grab('n3');
  assert.deepEqual(first.members.map(m=>[m.to,m.port]),[['n3',0],['n3',1],['n5',0]]);
  const g=s.grab('n3',1,1);
  assert.equal(g.part,'input');
  assert.equal(g.key,s.key('n3',1));
  assert.deepEqual(g.members,[0,1].map(port=>({
    key:s.key('n3',port),index:1,knots:s.points('n3',port),scope,from:'n2',to:'n3',port
  })));
  const before=structuredClone(s.workspace.bends);
  let next=s.graph;
  for (const m of g.members) next=editCanvas(next,'move-link',[],{
    oldFrom:m.from,oldTo:m.to,oldPort:m.port,from:'n1',to:m.to,port:m.port
  });
  s.edit({[scope]:next},g);
  for (const m of g.members) {
    assert.equal(s.workspace.bends.has(m.key),false);
    assert.deepEqual(s.points(m.to,m.port),m.knots.slice(m.index));
  }
  assert.deepEqual(position(s.points('n5')),[[220,200]]);
  assert.equal(s.grab('n5').members,undefined);
  assert.equal(s.graph.links.find(l=>l.to==='n4').from,'n2');
  const after=structuredClone(s.workspace.bends);
  s.undo();
  assert.deepEqual(s.workspace.bends,before);
  assert.equal(s.grab('n3').members.length,3);
  s.redo();
  assert.deepEqual(s.workspace.bends,after);
  assert.equal(s.grab('n3').members.length,2);
  drag(s.knot('n3'),456,238);
  assert.deepEqual(position(s.points('n3',1)),[[456,238],[710,200]]);
  assert.deepEqual(position(s.points('n3')),[[456,238],[660,200]]);
});

test('insertion on a shared segment propagates up to the split, respects the shortest capacity and undoes once',t=>{
  const s=scene(t);
  s.bend(420);
  s.branch();
  s.bend(240,1);
  assert.deepEqual(s.points('n3'),s.points('n3',1));
  assert.equal(s.grab('n3').members.length,2);
  s.undo();
  assert.deepEqual([0,1].map(p=>position(s.points('n3',p))),[[[420,200]],[[420,200]]]);
  s.redo();
  for (const x of [500,600,700,800]) s.bend(x);
  const before=structuredClone(s.workspace.bends),count=s.past.length;
  s.bend(330,1);
  assert.deepEqual(s.workspace.bends,before);
  assert.equal(s.past.length,count);
  s.wires.bend(s.arc('n3',1),null,0);
  assert.deepEqual(position(s.points('n3')),[[420,200],[500,200],[600,200],[700,200],[800,200]]);
  assert.deepEqual(position(s.points('n3',1)),[[420,200]]);
  s.undo();
  assert.deepEqual(s.workspace.bends,before);
  s.redo();
  assert.equal(s.grab('n3').members.length,2);
});

test('Ctrl, marquee, nested frame drags and Delete treat two shared points as two items',t=>{
  const s=scene(t);
  for (const x of [240,420,680]) s.bend(x);
  s.branch(1);
  const before=structuredClone(s.workspace.bends),mix=structuredClone(s.model.mix);
  s.layout.groups.set(1,{id:1,x:120,y:100,w:450,h:220,ids:[]});
  s.layout.groups.set(2,{id:2,x:160,y:120,w:360,h:170,ids:[]});
  s.mount();
  const selected=()=>s.board.querySelectorAll('.fx-knot.canvas-selected').length;
  const count=()=>s.dom.body.querySelector('.fx-toolbox-count').textContent;
  const ctrl={ctrlKey:true};
  fire(s.knot('n3',0,1),'pointerdown',event(240,200,ctrl));
  assert.equal(selected(),2);
  assert.equal(count(),'1');
  fire(s.knot('n3'),'pointerdown',event(240,200,ctrl));
  assert.equal(selected(),0);
  const head=()=>s.board.querySelector('[data-frame-id="1"] .fx-frame-head');
  const move=()=>{
    fire(head(),'pointerdown',event(200,110));
    s.dom.resetCounts();
    fire(head(),'pointermove',event(230,130));
    s.dom.pumpFrames();
    assert.equal(s.dom.count.dWrites,6,'one path update per wire even with two shared points');
    assert.deepEqual(position(s.points('n3')),[[270,220],[450,220],[680,200]]);
    assert.deepEqual(position(s.points('n3',1)),[[270,220],[450,220]]);
  };
  move();
  fire(s.viewport,'keydown',{key:'Escape'});
  assert.deepEqual(s.workspace.bends,before);
  assert.equal(s.past.length,4);
  move();
  fire(head(),'pointerup',event(230,130));
  assert.equal(s.past.length,5);
  const moved=structuredClone(s.workspace.bends);
  s.undo();
  assert.deepEqual(s.workspace.bends,before);
  s.redo();
  assert.deepEqual(s.workspace.bends,moved);
  fire(s.board,'pointerdown',event(260,210));
  fire(s.viewport,'pointerup',event(460,230));
  assert.equal(selected(),4);
  assert.equal(count(),'2');
  fire(s.viewport,'keydown',{key:'Delete'});
  assert.deepEqual(position(s.points('n3')),[[680,200]]);
  assert.deepEqual(s.points('n3',1),[]);
  assert.equal(selected(),0);
  assert.equal(s.board.querySelectorAll('.knot-selected').length,0);
  assert.equal(s.past.length,6);
  s.undo();
  assert.deepEqual(s.workspace.bends,moved);
  assert.equal(s.grab('n3').members.length,2);
  s.redo();
  assert.equal(s.board.querySelector('.fx-shared'),null);
  assert.deepEqual(s.model.mix,mix);
});

test('hidden links still participate, detached geometry does not, and stale captures cannot migrate a subset',t=>{
  const s=scene(t);
  s.bend(340);
  s.branch(0,'out',0);
  s.mount({omitOutput:true});
  assert.equal(s.arc('out'),null);
  assert.deepEqual(s.grab('n3').members.map(m=>m.to),['n3','out']);
  drag(s.knot('n3'),356,221);
  assert.deepEqual(s.points('out'),s.points('n3'));
  const g=s.grab('n3');
  const out=g.members.find(m=>m.to==='out');
  out.knots[0].x++;
  assert.equal(s.wires.current(g),false);
  out.knots[0].x--;
  assert.ok(s.wires.current(g));
  s.workspace.bends.set(out.key,structuredClone(out.knots));
  assert.equal(s.wires.current(g),false,'even an identical replacement is a different capture');
  const fresh=s.grab('n3');
  const link=s.graph.links.pop();
  assert.equal(link.to,'out');
  assert.equal(s.wires.current(fresh),false);
  s.graph.links.push(link);
  const before=structuredClone(s.workspace.bends),old=s.wires;
  const partial=editCanvas(s.graph,'link',[],{from:'n1',to:'n3',port:0});
  s.edit({[scope]:partial},fresh);
  assert.equal(old.current(fresh),false);
  assert.deepEqual(s.workspace.bends,before,'the affected ports must all have migrated');
  assert.equal(s.grab('out').members,undefined,'only one live link still goes through this point');
  assert.equal(s.board.querySelector('.fx-shared'),null);
  s.undo();
  assert.equal(s.grab('out').members.length,2);
  s.arc('n3').style.display='none';
  s.wires.redraw();
  fire(s.knot('out'),'pointerdown',event(356,221,{ctrlKey:true}));
  fire(s.viewport,'keydown',{key:'Delete'});
  assert.equal(s.workspace.bends.size,0);
  s.undo();
  assert.deepEqual(s.workspace.bends,before);
});

test('a sibling send receives independent positions even when branching from a shared trunk',t=>{
  const s=scene(t);
  s.bend(300);
  s.branch();
  const g=s.grab('n3',0,0,'output');
  const other=emptyGraph();
  other.feed={scope,from:'n2'};
  s.edit({[scope]:s.graph,[peer]:other},g,'out',0,peer);
  const copy=s.arc('out',0,peer);
  assert.deepEqual(s.points('out',0,peer),[{x:300,y:200}]);
  assert.equal(copy.querySelector('.fx-shared'),null);
  assert.equal(s.grab('n3').members.length,2);
  drag(s.knot('out',0,0,peer),391,233);
  assert.deepEqual(position(s.points('n3')),[[300,200]]);
  drag(s.knot('n3'),522,241);
  assert.deepEqual(position(s.points('n3',1)),[[522,241]]);
  assert.deepEqual(s.points('out',0,peer),[{x:391,y:233}]);
  s.undo();
  s.undo();
  s.undo();
  assert.equal(s.arc('out',0,peer),null);
  assert.equal(s.grab('n3').members.length,2);
  s.redo();
  assert.deepEqual(s.points('out',0,peer),[{x:300,y:200}]);
});

test('a full layout retires detached geometry before a live branch and restores it on undo',t=>{
  const s=scene(t);
  s.bend(300);
  const bends=s.workspace.bends;
  for (let i=1;i<512;i++) bends.set('retired-'+i,[{x:110,y:100}]);
  const before=structuredClone(bends);
  s.branch();
  assert.equal(bends.size,512);
  assert.equal(s.grab('n3').members.length,2);
  assert.equal(bends.has('retired-1'),false);
  s.undo();
  assert.deepEqual(bends,before);
  s.redo();
  assert.equal(bends.size,512);
  assert.equal(s.grab('n3').members.length,2);
});

test('a secondary up alone cannot move a shared reroute',t=>{
  const s=scene(t);
  s.bend(300);
  s.branch();
  const el=s.knot('n3');
  fire(el,'pointerdown',event(300,200));
  fire(el,'pointerup',event(401,251,{button:2,buttons:0}));
  assert.equal(s.wires.busy(),false);
  for (const port of [0,1]) assert.deepEqual(position(s.points('n3',port)),[[300,200]]);
  assert.equal(s.past.length,2);
});
