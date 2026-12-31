// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic socket gestures through the Studio menu, model and graph journal.
// ComfyUI_frontend f139c90: LinkConnector.dragFromRerouteToOutput and
// _connectOutputToReroute collect the target inputs of this reroute only.
import assert from 'node:assert/strict';
import test from 'node:test';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, canvasId, compileGraph, createNode, editGraph, emptyGraph, mixSnapshot } from '../packages/routes/workflow.mjs';
import { appearance } from '../apps/studio/canvas-wires.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';
import { canvasModel } from '../apps/studio/canvas-model.mjs';
import { graphTools } from '../apps/studio/graph-tools.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

const scope='bus.A1';
const link=(from,to,port=0)=>({from,to,port});
function fixture() {
  const graph=emptyGraph();
  for (const kind of ['gain','mono','mix','gate','delay','swap'])
    graph.nodes.push(createNode(graph,kind,200,100));
  // n5 is on the same output but never touches the grabbed point. n6
  // would form a cycle only on the secondary branch through n4.
  graph.links=[link('src','n1'),link('src','n2'),link('n1','n3'),link('n1','n3',1),
    link('n1','n4'),link('n1','n5'),link('n4','n6'),link('n3','out')];
  return graph;
}
const destinations=from=>[[from,'n3',0],[from,'n3',1],[from,'n4',0],['n1','n5',0]];
const inputs=graph=>destinations().map(([,to,port])=>[
  graph.links.find(l=>l.to===to && l.port===port)?.from,to,port
]);

function scene(t,lang='en',shared=true,scope='bus.A1') {
  const dom=createDom(), {doc,body}=dom;
  Object.assign(globalThis,{innerWidth:1200,innerHeight:800});
  const history=canvasHistory(), state={}, log=[], locks={};
  const model={mix:studioMix(),lang,positions:new Map(),past:[],future:[],recordLayout(layout,before,after,attach) {
    assert.equal(attach,true);
    log.push('attach');
    history.attach(model.past.at(-1),layout,before,after);
  }};
  assignRacks(model.mix,{[scope]:fixture()});
  const graph=()=>model.mix.racks[scope];
  let mounted, board;
  t.after(()=>{
    mounted?.dispose();
    dom.uninstall();
    delete globalThis.innerWidth;
    delete globalThis.innerHeight;
  });
  function apply(change,defer,graphEdit) {
    assert.equal(defer,false);
    assert.equal(graphEdit,true);
    log.push('commit');
    const before=mixSnapshot(model.mix);
    change();
    assert.ok(history.mark(before,model.mix));
    model.past.push(before);
    render();
  }
  // Seed only the initial visual layout. Every grab, preview, remount and
  // history entry below runs through the production wire layer.
  const visual=appearance(state,new Map(Object.entries(model.mix.racks)));
  const members=graph().links.slice(2,5).map((wire,i)=>{
    const key=visual.wire(scope,wire);
    const knots=[{x:300,y:90},{x:380,y:120},{x:480,y:120+i*60}];
    if (shared) { knots[0].shared=101; knots[1].shared=102; }
    visual.bends.set(key,knots);
    return {key,scope,...wire};
  });
  const tools=graphTools({model,apply,render,recorder:{
    allowed:()=>!locks.denied,status:()=>({active:locks.recording})
  }});
  function render() {
    mounted?.dispose();
    body.innerHTML='<button data-action="arrange"></button><div class="graph-hint"></div>'+
      '<div class="viewport"><div><div class="board"><div class="nodes"></div></div></div></div>';
    const viewport=doc.querySelector('.viewport');
    board=doc.querySelector('.board');
    board.style.width='1800px';
    board.style.height='900px';
    const route=model.mix.edges.find(e=>e.id===scope);
    const nodes=model.mix.buses.map(b=>({...b,kind:'bus'}));
    const locations=Object.fromEntries(nodes.map(({id},index)=>[id,{x:1420,y:200+index*200,w:100,h:70}]));
    if (route) {
      nodes.push({id:route.sourceNode,kind:'input'});
      locations[route.sourceNode]={x:20,y:200,w:100,h:70};
    }
    mounted=tools.mount({viewport,state,busy:()=>false,channelHandles:()=>[],session:{nodes}});
    // The shim parses HTML attributes but does not reflect them into dataset.
    for (const el of board.querySelectorAll('.fx-port')) el.dataset.port=el.getAttribute('data-port');
    mounted.place([],locations,1800,900,1800,900);
  }
  render();
  const card=id=>board.querySelector('[data-fx-key="'+scope+'/'+id+'"]');
  const port=(id,dir='out')=>card(id).querySelector('[data-port="'+dir+'"]');
  const button=id=>doc.querySelector('[data-patch="'+id+'"]');
  const review=()=>doc.querySelector('[data-patch-review]')?.textContent;
  const feedback=()=>doc.querySelector('.fx-feedback')?.textContent;
  function drag(target=port('n2'),source=board.querySelector('.fx-arc[data-to=n3][data-port="1"] .fx-reroute[data-index="1"] [data-socket=input]'),shiftKey=false) {
    doc.elementFromPoint=()=>target;
    fire(source,'pointerdown',{clientX:380,clientY:120,shiftKey});
    fire(source,'pointermove',{clientX:720,clientY:200,shiftKey});
    fire(source,'pointerup',{clientX:720,clientY:200,shiftKey});
    assert.equal(board.querySelector('.fx-ghost,.fx-legal,.fx-target'),null);
    assert.equal(mounted.busy(),false);
  }
  const travel=(from,to,allow=()=>true)=>history.travel(model,from,to,allow);
  return {model,state,graph,members,locks,log,drag,port,card,button,review,feedback,render,
    undo:allow=>travel(model.past,model.future,allow),redo:()=>travel(model.future,model.past)};
}

for (const lang of ['en','zh']) test('shared source preview lists each input and cancels cleanly · '+lang,t=>{
  const s=scene(t,lang);
  const before=structuredClone(s.model.mix), bends=structuredClone(s.state.bends);
  s.drag(s.card('n2'));
  const confirm=s.button('confirm-reroute');
  assert.ok(confirm);
  assert.match(confirm.textContent,lang==='zh'?/确认换源.*3 条/:/Confirm source change.*3 links/);
  assert.match(s.review(),lang==='zh'?/目标端口 · n3 A、n3 B、n4 A/:/Target ports · n3 A, n3 B, n4 A/);
  assert.match(s.review(),lang==='zh'?/涉及的输出 · A1/:/Affected outputs · A1/);
  assert.doesNotMatch(s.review(),/n5/);
  assert.equal(s.button('confirm-fan'),null);
  assert.deepEqual(s.log,[]);
  fire(s.button('cancel'),'click');
  assert.equal(s.button('confirm-reroute'),null);
  assert.deepEqual(s.model.mix,before);
  assert.deepEqual(s.state.bends,bends);
  assert.equal(s.model.past.length,0);
});

test('one confirmation and one undo/redo move all targets and bends past a later mic mute',t=>{
  const s=scene(t), {model,state}=s;
  const original=structuredClone(state.bends), initial=compileGraph(s.graph());
  const ids=s.graph().nodes.map(canvasId);
  s.drag();
  assert.deepEqual(inputs(s.graph()),destinations('n1'));
  assert.deepEqual(state.bends,original);
  assert.equal(model.past.length,0);
  fire(s.button('confirm-reroute'),'click');
  assert.deepEqual(s.log,['commit','attach']);
  assert.equal(model.past.length,1);
  assert.deepEqual(inputs(s.graph()),destinations('n2'));
  assert.deepEqual(s.graph().nodes.map(canvasId),ids);
  const after=structuredClone(state.bends), changed=compileGraph(s.graph());
  assert.deepEqual(changed,[['mono',0,0],['mix',1,1,-6,-6]]);
  assert.equal(after.size,3);
  const visual=appearance(state,new Map(Object.entries(model.mix.racks)));
  for (const {key,to,port} of s.members) {
    assert.equal(after.has(key),false);
    assert.deepEqual(after.get(visual.wire(scope,link('n2',to,port))),original.get(key).slice(1));
  }
  model.past.push(mixSnapshot(model.mix));
  model.mix.inputs[0].mute=true;
  assert.equal(s.undo(()=>false),'blocked');
  assert.deepEqual(state.bends,after);
  assert.equal(model.past.length,2);
  assert.equal(s.undo(),'moved');
  assert.equal(model.mix.inputs[0].mute,true);
  assert.equal(model.past.length,1);
  assert.deepEqual(inputs(s.graph()),destinations('n1'));
  assert.deepEqual(compileGraph(s.graph()),initial);
  assert.deepEqual(state.bends,original);
  assert.equal(s.redo(),'moved');
  assert.equal(model.mix.inputs[0].mute,true);
  assert.deepEqual(inputs(s.graph()),destinations('n2'));
  assert.deepEqual(compileGraph(s.graph()),changed);
  assert.deepEqual(state.bends,after);
  assert.equal(model.future.length,0);
});

test('a secondary loop, wrong direction, foreign rack or a lock blocks the entire preview',t=>{
  const s=scene(t), before=structuredClone(s.model.mix);
  for (const target of [s.port('n6'),s.card('n4'),s.port('n1'),s.port('n2','in'),null]) {
    s.drag(target);
    assert.equal(s.button('confirm-reroute'),null);
  }
  s.card('n2').dataset.scope='bus.A2';
  s.drag();
  assert.equal(s.button('confirm-reroute'),null);
  s.card('n2').dataset.scope=scope;
  for (const lock of ['denied','recording']) {
    s.locks[lock]=true;
    s.drag();
    assert.equal(s.button('confirm-reroute'),null);
    s.locks[lock]=false;
  }
  const member=s.members.at(-1);
  for (const invalid of [{scope:'bus.A2'},{to:'n3',port:0},{port:1},{port:undefined},{from:'n2'},{to:'rec'}]) {
    const targets=[...s.members.slice(0,2),{...member,...invalid}];
    assert.throws(()=>editCanvas(s.graph(),'reroute',[],{scope,from:'n1',replacement:'n2',targets}));
  }
  assert.deepEqual(s.model.mix,before);
  assert.equal(s.model.past.length,0);
});

test('confirmation rechecks geometry, processor identities, cables and recording state',t=>{
  const s=scene(t);
  for (const change of [
    ()=>{
      const key=s.members[2].key;
      s.state.bends.set(key,s.state.bends.get(key).slice());
    },
    ()=>{s.locks.denied=true;},
    ()=>{s.locks.recording=true;},
    ()=>{s.graph().links[4].from='src';},
    ...['n1','n2','n3','n4'].map(id=>()=>{
      const graph=s.graph(), i=graph.nodes.findIndex(n=>n.id===id);
      graph.nodes[i]=structuredClone(graph.nodes[i]);
    })
  ]) {
    const original=editGraph(s.graph());
    const bends=structuredClone(s.state.bends);
    s.drag();
    const button=s.button('confirm-reroute');
    assert.ok(button);
    change();
    const before=structuredClone(s.model.mix);
    fire(button,'click');
    assert.deepEqual(s.model.mix,before);
    assert.deepEqual(s.state.bends,bends);
    assert.equal(s.model.past.length,0);
    assert.equal(s.log.includes('commit'),false);
    Object.assign(s.locks,{denied:false,recording:false});
    s.model.mix.racks[scope]=original;
    s.render();
  }
});

test('Shift on the original output still previews all four links as a fan',t=>{
  const s=scene(t);
  const before=structuredClone(s.state.bends);
  s.drag(s.port('n2'),s.port('n1'),true);
  assert.equal(s.button('confirm-reroute'),null);
  const fan=s.button('confirm-fan');
  assert.match(fan.textContent,/4 links/);
  assert.match(s.review(),/n5 A/);
  fire(fan,'click');
  assert.equal(s.graph().links.filter(l=>l.from==='n2').length,4);
  assert.deepEqual(s.log,['commit','attach']);
  const visual=appearance(s.state,new Map(Object.entries(s.model.mix.racks)));
  for (const {key,to,port} of s.members) {
    assert.equal(visual.bends.has(key),false);
    assert.deepEqual(visual.bends.get(visual.wire(scope,link('n2',to,port))),before.get(key));
  }
  assert.equal(s.undo(),'moved');
  assert.deepEqual(s.state.bends,before);
});

test('a pending whole-output change rejects recycled processors and newly locked racks',t=>{
  const s=scene(t), before=structuredClone(s.state.bends);
  for (const change of [
    ()=>{s.graph().nodes[2]=structuredClone(s.graph().nodes[2]);},
    ()=>{s.locks.recording=true;}
  ]) {
    s.drag(s.port('n2'),s.port('n1'),true);
    const confirm=s.button('confirm-fan');
    assert.ok(confirm);
    change();
    fire(confirm,'click');
    assert.deepEqual(s.log,[]);
    assert.deepEqual(inputs(s.graph()),destinations('n1'));
    assert.deepEqual(s.state.bends,before);
    s.render();
  }
});

test('disconnect retires only the detached bends and a fresh link cannot rejoin an old trunk',t=>{
  const s=scene(t);
  const before=structuredClone(s.state.bends), {key}=s.members[1];
  fire(s.port('n3','b'),'pointerdown',{altKey:true,clientX:400,clientY:180});
  assert.equal(inputs(s.graph())[1][0],undefined);
  const after=structuredClone(before);
  after.delete(key);
  assert.deepEqual(s.state.bends,after);
  assert.deepEqual(s.log,['commit','attach']);
  assert.equal(s.undo(),'moved');
  assert.deepEqual(s.state.bends,before);
  assert.equal(s.redo(),'moved');
  assert.deepEqual(s.state.bends,after);
  s.render();
  s.drag(s.port('n3','b'),s.port('n1'));
  assert.deepEqual(inputs(s.graph()),destinations('n1'));
  assert.deepEqual(s.state.bends,after);
});

test('a hidden send still owns its local and tapped bends after a visible edit',t=>{
  const s=scene(t);
  const owner='in1:A1',peer='in1:A2';
  assignRacks(s.model.mix,{[scope]:s.graph(),[owner]:fixture(),[peer]:{...emptyGraph(),feed:{scope:owner,from:'n3'}}});
  const racks=new Map(Object.entries(s.model.mix.racks)), visual=appearance(s.state,racks);
  const hidden=[owner,peer].map(id=>visual.wire(id,racks.get(id).links.at(-1)));
  for (const key of hidden) visual.bends.set(key,[{x:170,y:60}]);
  s.render();
  fire(s.port('n3','b'),'pointerdown',{altKey:true,clientX:400,clientY:180});
  assert.equal(visual.bends.size,4);
  for (const key of hidden) assert.deepEqual(visual.bends.get(key),[{x:170,y:60}]);
});

test('a newly tapped send invalidates the pending review without changing the edited rack',t=>{
  const owner='in1:A1', other='in1:A2';
  const s=scene(t,'en',true,owner), {mix}=s.model;
  const before=structuredClone(s.state.bends);
  s.drag();
  const confirm=s.button('confirm-reroute');
  assert.ok(confirm);
  assert.match(s.review(),/Affected outputs · A1/);
  assert.doesNotMatch(s.review(),/A2/);
  assignRacks(mix,{...mix.racks,[other]:{...emptyGraph(),feed:{scope:owner,from:'n3'}}});
  fire(confirm,'click');
  assert.match(s.feedback(),/Affected outputs changed/);
  assert.deepEqual(s.log,[]);
  assert.deepEqual(inputs(s.graph()),destinations('n1'));
  assert.deepEqual(s.state.bends,before);
  assert.equal(mix.racks[other].feed.from,'n3');
});

test('confirming a shared source preserves the sibling tap and both send gains',t=>{
  const owner='in1:A1', other='in1:A2';
  const s=scene(t,'en',true,owner), {mix}=s.model;
  mix.edges.find(edge=>edge.id===owner).gain=-3;
  mix.edges.find(edge=>edge.id===other).gain=-12;
  assignRacks(mix,{...mix.racks,[other]:{...emptyGraph(),feed:{scope:owner,from:'n3'}}});
  const before=structuredClone(s.state.bends), sends=structuredClone(mix.edges);
  s.render();
  s.drag();
  assert.match(s.review(),/Affected outputs · A1, A2/);
  fire(s.button('confirm-reroute'),'click');
  assert.deepEqual(inputs(s.graph()),destinations('n2'));
  assert.deepEqual(s.log,['commit','attach']);
  assert.equal(s.state.bends.size,3);
  assert.deepEqual(mix.racks[other].feed,{scope:owner,from:'n3'});
  assert.deepEqual(mix.edges,sends);
  assert.equal(s.undo(),'moved');
  assert.deepEqual(s.state.bends,before);
  assert.deepEqual(s.model.mix.edges,sends);
});

test('a single member keeps the direct input-socket move on Mix B',t=>{
  const s=scene(t,'en',false);
  s.drag();
  assert.equal(s.button('confirm-reroute'),null);
  assert.deepEqual(s.log,['commit','attach']);
  const expected=destinations('n1');
  expected[1][0]='n2';
  assert.deepEqual(inputs(s.graph()),expected);
  assert.equal(s.undo(),'moved');
  assert.deepEqual(inputs(s.graph()),destinations('n1'));
});

test('guard legacy dry comparisons only if the edited inputs reach the output',()=>{
  const graph=fixture();
  graph.bypass=true;
  graph.links=graph.links.filter(l=>l.to!=='n2');
  const targets=graph.links.filter(l=>l.to==='n3').map(l=>({scope,...l}));
  const args={scope,from:'n1',replacement:'n2',targets};
  const cut=editCanvas(graph,'reroute',[],args);
  assert.equal(cut.guardBypass,true);
  assert.deepEqual(compileGraph(cut),[['silence',0,0]]);
  graph.links.at(-1).from='n5';
  const original=structuredClone(graph);
  const island=editCanvas(graph,'reroute',[],args);
  assert.equal(island.guardBypass,undefined);
  assert.deepEqual(compileGraph(island),[]);
  assert.deepEqual(graph,original);
});

test('preview accounts for delay histories on all affected sends without applying a mix',()=>{
  const mix=studioMix(8,8), graph=fixture();
  const [owner,...peers]=mix.edges.filter(e=>e.sourceNode==='in1');
  const scope=owner.id;
  const delay=graph.nodes.find(n=>n.kind==='delay');
  graph.nodes[graph.nodes.findIndex(n=>n.id==='n2')]={...delay,id:'n2'};
  const racks={[scope]:graph};
  for (const {id} of peers) racks[id]={...emptyGraph(),feed:{scope,from:'n3'}};
  assignRacks(mix,racks);
  let commits=0;
  const edits=canvasModel({model:{mix},recorder:{allowed:()=>true},apply:()=>commits++});
  const targets=graph.links.slice(2,5).map(l=>({scope,...l}));
  const args={scope,source:editGraph(graph),from:'n1',replacement:'n2',targets};
  assert.equal(edits.change('preview-reroute',[scope],args),true);
  // The replacement activates eight copies of n2. One more active delay
  // would exceed the budget even though the edited rack alone is valid.
  assignRacks(mix,{...racks,'bus.A1':editCanvas(emptyGraph(),'add',[],{kind:'delay'})});
  const before=structuredClone(mix);
  assert.equal(edits.change('preview-reroute',[scope],args),false);
  assert.equal(edits.change('reroute',[scope,peers[0].id],args),false);
  assert.equal(edits.change('reroute',[peers[0].id],args),false);
  assert.equal(commits,0);
  assert.deepEqual(mix,before);
});

test('a recycled upstream tap cannot authorize changing a shared src cable',()=>{
  const mix=studioMix(4,2), scope='in1:A2', upstream='in1:A1';
  const graph=fixture();
  graph.feed={scope:upstream,from:'n1'};
  const targets=graph.links.slice(2,5);
  for (const l of targets) l.from='src';
  assignRacks(mix,{[scope]:graph,[upstream]:fixture()});
  const tap=mix.racks[upstream].nodes.find(n=>n.id==='n1');
  const args={scope,source:editGraph(graph),from:'src',replacement:'n2',
    targets:targets.map(l=>({scope,...l})),feedId:canvasId(tap)};
  let commits=0;
  const edits=canvasModel({model:{mix},recorder:{allowed:()=>true},apply:()=>commits++});
  assert.equal(edits.change('preview-reroute',[scope],args),true);
  mix.racks[upstream]=structuredClone(mix.racks[upstream]);
  assert.equal(edits.change('reroute',[scope],args),false);
  assert.equal(commits,0);
  assert.deepEqual(mix.racks[scope],graph);
});

// ComfyUI_frontend f139c90d, reduceGesture.test.ts. Exercise the mounted
// Studio wire listener with deterministic times and client coordinates.
function wireClicks(t) {
  const s=scene(t),board=s.card('n1').closest('.board');
  const hit=board.querySelector('.fx-arc[data-to=n3][data-port="1"] .hit');
  const arc=hit.closest('.fx-arc');
  arc.getClientRects=()=>[arc.getBoundingClientRect()];
  const viewport=board.closest('.viewport');
  const click=(timeStamp,clientX=300)=>hit.dispatchEvent({
    type:'click',detail:1,button:0,timeStamp,clientX,clientY:160
  });
  click(100);
  assert.ok(arc.classList.contains('canvas-selected'));
  assert.ok(!s.button('gain'));
  return {s,hit,viewport,click};
}

test('wire clicks far apart stay single and the nearer pair opens search',t=>{
  const {s,click}=wireClicks(t);
  click(200,319);
  assert.ok(!s.button('gain'));
  click(499,337);
  assert.ok(s.button('gain'));
  assert.equal(s.model.past.length,0);
});

test('wire clicks at the time limit stay single',t=>{
  const {s,click}=wireClicks(t);
  click(400);
  assert.ok(!s.button('gain'));
  assert.equal(s.model.past.length,0);
});

test('wire clicks on either side of a context menu cannot form a double click',t=>{
  const {s,hit,viewport,click}=wireClicks(t);
  viewport.oncontextmenu({target:hit,button:2,clientX:300,clientY:160,timeStamp:150,
    preventDefault(){},stopPropagation(){}});
  const add=s.button('add');
  assert.ok(add);
  fire(add,'keydown',{key:'Escape'});
  assert.ok(!s.button('add'));
  click(200);
  assert.ok(!s.button('gain'));
  assert.equal(s.model.past.length,0);
});

test('wire clicks separated by a blank click do not open search',t=>{
  const {s,viewport,click}=wireClicks(t);
  // A blank pan captures the pointer on the viewport, above the board.
  fire(viewport,'pointerdown',{clientX:8,clientY:8});
  fire(viewport,'pointerup',{clientX:8,clientY:8,buttons:0});
  fire(viewport,'click',{clientX:8,clientY:8});
  click(200);
  assert.ok(!s.button('gain'));
  assert.equal(s.model.past.length,0);
});
