// SPDX-License-Identifier: AGPL-3.0-only
// Dropping a mixer input onto an effect card must explain the safe repair
// without changing cable legality, routing, recording locks or rack limits.
import assert from 'node:assert/strict';
import test from 'node:test';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, createNode, emptyGraph } from '../packages/routes/workflow.mjs';
import { graphTools } from '../apps/studio/graph-tools.mjs';
import { createDom } from './canvas-dom-shim.mjs';

function graphOf(kind) {
  const graph=emptyGraph();
  const node=createNode(graph,kind,200,100);
  graph.nodes.push(node);
  graph.links=[{from:'src',to:node.id,port:0},{from:node.id,to:'out',port:0}];
  return graph;
}

function scene(t,lang) {
  const dom=createDom(), {doc,body}=dom;
  Object.assign(globalThis,{innerWidth:1200,innerHeight:800});
  const model={mix:studioMix(2,2),lang,positions:new Map(),past:[],future:[],recordLayout(){},
    strips:{showMixer(){},showGraph(){return true;},open(){},visible(){return true;}}};
  model.mix.edges.find(edge=>edge.id==='in1:A1').enabled=true;
  assignRacks(model.mix,{
    'in1:A1':graphOf('mix'),
    'in2:A1':graphOf('gain'),
    'bus.A2':graphOf('gain')
  });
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
    change();
    render();
  }
  const tools=graphTools({model,apply,render,recorder:{
    allowed:()=>true,status:()=>({active:false})
  }});
  function render() {
    mounted?.dispose();
    body.innerHTML='<button data-action="arrange"></button><div class="graph-hint"></div>'+
      '<div class="viewport"><div><div class="board"><div class="nodes"></div></div></div></div>';
    const viewport=doc.querySelector('.viewport');
    board=doc.querySelector('.board');
    board.style.width='1800px';
    board.style.height='900px';
    const nodes=[...model.mix.inputs,...model.mix.buses.map(b=>({...b,kind:'bus'}))];
    const locations={};
    model.mix.inputs.forEach((item,i)=>locations[item.id]={x:20,y:180+i*180,w:100,h:70});
    model.mix.buses.forEach((item,i)=>locations[item.id]={x:1420,y:180+i*180,w:100,h:70});
    mounted=tools.mount({viewport,state:{},busy:()=>false,channelHandles:()=>[],session:{nodes}});
    mounted.place([],locations,1800,900,1800,900);
  }
  render();
  const card=(scope,id='n1')=>board.querySelector('.fx-card[data-fx-key="'+scope+'/'+id+'"]');
  const port=(scope,dir,id='n1')=>card(scope,id).querySelector('[data-port="'+dir+'"]');
  const feedback=()=>doc.querySelector('.fx-feedback');
  const drop=(source,target)=>{
    doc.elementFromPoint=()=>target;
    mounted.inputDrop({clientX:600,clientY:400},source);
  };
  return {model,card,port,feedback,drop};
}

for (const lang of ['zh','en']) test('input drops explain the exact rack mismatch and keep same-send fanout · '+lang,t=>{
  const s=scene(t,lang), zh=lang==='zh';
  const tx=(cn,en)=>zh?cn:en;

  s.drop('in1',s.port('in1:A1','out'));
  assert.equal(s.feedback().hidden,false);
  assert.match(s.feedback().textContent,tx(/输出端口.*输入端/s,/output port.*target input/s));
  assert.doesNotMatch(s.feedback().textContent,tx(/反馈环路/,/cycles/));

  s.drop('in1',s.port('in2:A1','in'));
  assert.equal(s.feedback().hidden,false);
  assert.match(s.feedback().textContent,tx(/IN 02.*不属于 IN 01/s,/IN 02.*not IN 01/s));
  assert.match(s.feedback().textContent,tx(/送出.*调音台/s,/send.*mixer/s));

  s.drop('in1',s.port('bus.A2','in'));
  assert.equal(s.feedback().hidden,false);
  assert.match(s.feedback().textContent,tx(/A2 总线.*总线级效果/s,/bus-wide effect on all of A2/s));
  assert.match(s.feedback().textContent,tx(/调音台.*送出.*总线电平/s,/mixer.*send.*bus level/s));

  s.feedback().hidden=true;
  s.drop('in1',s.port('in1:A1','b'));
  assert.equal(s.feedback().hidden,true);
  assert.deepEqual(s.model.mix.racks['in1:A1'].links
    .filter(link=>link.from==='src' && link.to==='n1')
    .map(link=>link.port).sort(),[0,1]);
});
