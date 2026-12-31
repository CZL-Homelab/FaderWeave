// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic socket gestures through the Studio menu, model and graph journal.
// ComfyUI_frontend f139c90: LinkConnector.dragFromRerouteToOutput and
// _connectOutputToReroute collect the target inputs of this reroute only.
import assert from 'node:assert/strict';
import test from 'node:test';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, canvasId, compileGraph, createNode, editGraph, emptyGraph, mixSnapshot } from '../packages/routes/workflow.mjs';
import { canvasBoard } from '../apps/studio/canvas-board.mjs';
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

function scene(t,lang='en') {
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
  let mounted, view, grab, board;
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
  // Supply the wire layer's group contract independently of how it stores
  // shared points. All signals, menu buttons and history are production code.
  function createBoard(options) {
    const {visual}=options;
    const result=canvasBoard(options);
    if (!grab) {
      const members=graph().links.slice(2,5).map((wire,i)=>{
        const key=visual.wire(scope,wire);
        const knots=[{x:300,y:90},{x:380,y:120},{x:480,y:120+i*60}];
        visual.bends.set(key,knots);
        return {key,knots,index:1,scope,...wire};
      });
      const {key,knots,index}=members[1];
      grab={key,knots,index,part:'input',members};
    }
    result.wires.grab=()=>grab;
    result.wires.current=value=>{
      assert.equal(value,grab);
      assert.equal(result,view);
      log.push('current');
      return !locks.stale;
    };
    result.wires.inherit=(value,id,to,port)=>{
      assert.equal(value,grab);
      assert.equal(result,view);
      assert.deepEqual([id,to,port],[scope,'n3',1]);
      log.push('inherit');
      for (const member of value.members) {
        const wire=graph().links.find(l=>l.to===member.to && l.port===member.port);
        visual.bends.delete(member.key);
        visual.bends.set(visual.wire(id,wire),member.knots.slice(member.index));
      }
    };
    view=result;
    return result;
  }
  const tools=graphTools({model,apply,render,createBoard,recorder:{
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
    mounted=tools.mount({viewport,state,busy:()=>false,channelHandles:()=>[],
      session:{nodes:model.mix.buses.map(b=>({...b,kind:'bus'}))}});
    // The shim parses HTML attributes but does not reflect them into dataset.
    for (const el of board.querySelectorAll('.fx-port')) el.dataset.port=el.getAttribute('data-port');
    view.place([],{[scope]:{x:1420,y:200,w:100,h:70}},1800,900,1800,900);
  }
  render();
  const card=id=>view.cards.get(scope+'/'+id);
  const port=(id,dir='out')=>card(id).querySelector('[data-port="'+dir+'"]');
  const button=id=>doc.querySelector('[data-patch="'+id+'"]');
  function drag(target=port('n2'),source=board.querySelector('.fx-arc[data-to=n3][data-port="1"] [data-socket=input]'),shiftKey=false) {
    doc.elementFromPoint=()=>target;
    fire(source,'pointerdown',{clientX:380,clientY:120,shiftKey});
    fire(source,'pointermove',{clientX:720,clientY:200,shiftKey});
    fire(source,'pointerup',{clientX:720,clientY:200,shiftKey});
    assert.equal(board.querySelector('.fx-ghost,.fx-legal,.fx-target'),null);
    assert.equal(mounted.busy(),false);
  }
  const travel=(from,to,allow=()=>true)=>history.travel(model,from,to,allow);
  return {model,state,graph,grab,locks,log,drag,port,card,button,render,
    undo:allow=>travel(model.past,model.future,allow),redo:()=>travel(model.future,model.past)};
}

for (const lang of ['en','zh']) test('shared source preview lists each input and cancels cleanly · '+lang,t=>{
  const s=scene(t,lang);
  const before=structuredClone(s.model.mix), bends=structuredClone(s.state.bends);
  s.drag(s.card('n2'));
  const confirm=s.button('confirm-reroute');
  assert.ok(confirm);
  assert.match(confirm.textContent,lang==='zh'?/确认换源.*3 条/:/Confirm source change.*3 links/);
  assert.match(confirm.textContent,/n3 A, n3 B, n4 A/);
  assert.doesNotMatch(confirm.textContent,/n5/);
  assert.equal(s.button('confirm-fan'),null);
  assert.deepEqual(s.log,['current']);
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
  assert.deepEqual(s.log,['current','current','commit','inherit','attach']);
  assert.equal(model.past.length,1);
  assert.deepEqual(inputs(s.graph()),destinations('n2'));
  assert.deepEqual(s.graph().nodes.map(canvasId),ids);
  const after=structuredClone(state.bends), changed=compileGraph(s.graph());
  assert.deepEqual(changed,[['mono',0,0],['mix',1,1,-6,-6]]);
  assert.equal(after.size,3);
  for (const {key} of s.grab.members) assert.equal(after.has(key),false);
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
  for (const lock of ['denied','recording','stale']) {
    s.locks[lock]=true;
    s.drag();
    assert.equal(s.button('confirm-reroute'),null);
    s.locks[lock]=false;
  }
  const member=s.grab.members.at(-1);
  for (const invalid of [{scope:'bus.A2'},{to:'n3',port:0},{port:1},{port:undefined},{from:'n2'},{to:'rec'}]) {
    s.grab.members[2]={...member,...invalid};
    s.drag();
    assert.equal(s.button('confirm-reroute'),null);
  }
  assert.deepEqual(s.model.mix,before);
  assert.equal(s.model.past.length,0);
});

test('confirmation rechecks geometry, processor identities, cables and recording state',t=>{
  const s=scene(t);
  for (const change of [
    ()=>{s.locks.stale=true;},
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
    Object.assign(s.locks,{stale:false,denied:false,recording:false});
    s.model.mix.racks[scope]=original;
    s.render();
  }
});

test('Shift on the original output still previews all four links as a fan',t=>{
  const s=scene(t);
  s.drag(s.port('n2'),s.port('n1'),true);
  assert.equal(s.button('confirm-reroute'),null);
  const fan=s.button('confirm-fan');
  assert.match(fan.textContent,/4 links.*n5 A/);
  fire(fan,'click');
  assert.equal(s.graph().links.filter(l=>l.from==='n2').length,4);
  assert.deepEqual(s.log,['commit']);
});

test('a single member keeps the direct input-socket move on Mix B',t=>{
  const s=scene(t);
  s.grab.members=[s.grab.members[1]];
  s.drag();
  assert.equal(s.button('confirm-reroute'),null);
  assert.deepEqual(s.log,['current','commit','inherit','attach']);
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
