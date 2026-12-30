// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { captureTemplate, instantiateTemplate, validateTemplate } from '../apps/studio/canvas-templates.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { compileGraph, emptyGraph, makePreset, validateGraph, withRecorder } from '../packages/routes/workflow.mjs';

const add=(graph,kind,args={})=>editCanvas(graph,'add',[],{kind,...args});
const node=(graph,id)=>graph.nodes.find(n=>n.id===id);

function sample() {
  let graph=makePreset('parallel');
  graph=withRecorder(graph);
  graph=add(graph,'note');
  node(graph,'n4').text='Room memo';
  node(graph,'n4').color='rose';
  node(graph,'n1').bypass=true;
  node(graph,'n2').bypass=true;
  node(graph,'n2').muted=true;
  return graph;
}

test('capture copies intrinsic parameters internally and normalizes coordinates and ids',()=>{
  const graph=sample();
  const before=structuredClone(graph);
  const ids=['n3','n2','n4'];
  const template=captureTemplate(graph,ids,[{x:410,y:270},{x:110,y:70},{x:700,y:130}],'  Parallel room  ');
  assert.deepEqual(graph,before);
  assert.deepEqual(Object.keys(template).sort(),['graph','name','version']);
  assert.equal(template.version,1);
  assert.equal(template.name,'Parallel room');
  assert.deepEqual(template.graph.nodes.map(n=>({id:n.id,kind:n.kind,x:n.x,y:n.y})),[
    {id:'n1',kind:'mix',x:300,y:200},
    {id:'n2',kind:'softclip',x:0,y:0},
    {id:'n3',kind:'note',x:590,y:60}
  ]);
  assert.equal(template.graph.nodes[0].values.length,2);
  assert.equal(template.graph.nodes[1].bypass,true);
  assert.equal(template.graph.nodes[1].values[0],8);
  assert.equal(template.graph.nodes[2].text,'Room memo');
  assert.equal(template.graph.nodes[2].color,'rose');
  // Only the internal softclip -> mixer return cable is kept.
  assert.deepEqual(template.graph.links,[{from:'n2',to:'n1',port:1}]);
  assert.deepEqual(validateTemplate(template),template);
});

test('capture rejects terminals, duplicates, mismatched positions and empty names',()=>{
  const graph=sample();
  for (const ids of [['src'],['out'],['rec'],['n1','n1'],[],['missing']]) {
    assert.throws(()=>captureTemplate(graph,ids,ids.map(()=>({x:0,y:0})),'Name'));
  }
  assert.throws(()=>captureTemplate(graph,['n1'],[],'Name'));
  assert.throws(()=>captureTemplate(graph,['n1'],[{x:0,y:0}],'   '));
  assert.throws(()=>captureTemplate(graph,['n1'],[{x:NaN,y:0}],'Name'));
  assert.throws(()=>captureTemplate(graph,['n1'],[{x:0,y:0,extra:1}],'Name'));
  assert.throws(()=>captureTemplate(graph,['n1'],[{x:0,y:0}],'Bad\u0007name'));
});

test('validateTemplate rejects unknown fields, bad values, links, cycles and limits',()=>{
  const graph=add(add(emptyGraph(),'gain'),'reverb');
  const template=captureTemplate(graph,['n1','n2'],[{x:0,y:0},{x:280,y:0}],'Chain');
  const mutate=change=>{
    const copy=structuredClone(template);
    change(copy);
    return ()=>validateTemplate(copy);
  };
  assert.throws(mutate(t=>{t.extra=true;}));
  assert.throws(mutate(t=>{t.version=2;}));
  assert.throws(mutate(t=>{t.name='';}));
  assert.throws(mutate(t=>{t.graph.bypass=false;}));
  assert.throws(mutate(t=>{t.graph.nodes[0].extra='x';}));
  assert.throws(mutate(t=>{t.graph.nodes[0].exec='run';}));
  assert.throws(mutate(t=>{t.graph.nodes[0].values[0]=Infinity;}));
  assert.throws(mutate(t=>{t.graph.nodes[0].values[0]=999;}));
  assert.throws(mutate(t=>{t.graph.nodes[0].x=-1;}));
  assert.throws(mutate(t=>{t.graph.nodes[0].id='src';}));
  assert.throws(mutate(t=>{t.graph.nodes[0].muted='yes';}));
  assert.throws(mutate(t=>{t.graph.nodes[0].color='rose';}));
  assert.throws(mutate(t=>{t.graph.links.push({from:'n1',to:'out',port:0});}));
  assert.throws(mutate(t=>{t.graph.links.push({from:'n1',to:'n2',port:0,label:'x'});}));
  assert.throws(mutate(t=>{t.graph.nodes=[];t.graph.links=[];}));
  assert.throws(()=>validateTemplate(null));
  assert.throws(()=>validateTemplate({version:1,name:'X',graph:{nodes:[],links:[]}}));

  const cyclic=structuredClone(template);
  cyclic.graph.links.push({from:'n2',to:'n1',port:1});
  // n2's port 0 is free; n1 already receives a cable at port 0, so cover both cases.
  assert.throws(()=>validateTemplate(cyclic));
  const cycle=structuredClone(template);
  cycle.graph.links=[{from:'n2',to:'n1',port:1},{from:'n1',to:'n2',port:0}];
  assert.throws(()=>validateTemplate(cycle));

  const notes=structuredClone(template);
  notes.graph.nodes[0]={id:'n1',kind:'note',x:0,y:0,values:[],bypass:false,text:'ok'};
  notes.graph.nodes[1]={id:'n2',kind:'note',x:10,y:0,values:[],bypass:false,text:'ok',color:'mint'};
  notes.graph.links=[];
  assert.equal(validateTemplate(notes).graph.nodes.length,2);
  notes.graph.nodes[0].text='bad\u202e';
  assert.throws(()=>validateTemplate(notes));
  notes.graph.nodes[0].text='ok';
  notes.graph.links=[{from:'n1',to:'n2',port:0}];
  assert.throws(()=>validateTemplate(notes));

  const tooMany=structuredClone(template);
  tooMany.graph.nodes=Array.from({length:29},(_,i)=>({
    id:'n'+(i+1),kind:'mono',x:0,y:0,values:[],bypass:false
  }));
  tooMany.graph.links=[];
  assert.throws(()=>validateTemplate(tooMany));
});

test('instantiateTemplate pastes fresh detached nodes and leaves graph, bypass and template intact',()=>{
  let target=makePreset('voice');
  target=editCanvas(target,'chain');
  const targetBefore=structuredClone(target);
  let source=withRecorder(add(add(emptyGraph(),'reverb'),'note'));
  source=editCanvas(source,'parallel',['n1']);
  const template=captureTemplate(source,['n1','n2','n3'],[
    {x:290,y:20},{x:150,y:240},{x:10,y:20}
  ],'Space');
  const templateBefore=structuredClone(template);
  const originalIds=new Set(source.nodes.map(n=>n.id));
  const next=instantiateTemplate(target,template);
  assert.deepEqual(target,targetBefore);
  assert.deepEqual(template,templateBefore);
  assert.equal(next.bypass,true);
  assert.equal(next.guardBypass,true);
  assert.deepEqual(compileGraph(next),compileGraph(target));
  const added=next.nodes.slice(target.nodes.length);
  assert.equal(added.length,3);
  assert.ok(added.every(n=>!originalIds.has(n.id)));
  assert.equal(new Set(next.nodes.map(n=>n.id)).size,next.nodes.length);
  assert.deepEqual(added.map(n=>n.kind),['reverb','note','mix']);
  const addedIds=new Set(added.map(n=>n.id));
  const internal=next.links.filter(l=>addedIds.has(l.from)||addedIds.has(l.to));
  assert.equal(internal.length,1);
  assert.ok(addedIds.has(internal[0].from)&&addedIds.has(internal[0].to));
  assert.equal(next.links.some(l=>addedIds.has(l.from)&&!addedIds.has(l.to)&&l.to!=='out'&&l.to!=='rec'),false);
  assert.equal(next.links.some(l=>addedIds.has(l.to)&&!addedIds.has(l.from)),false);
  // Relative geometry is preserved apart from the normal paste offset.
  const mixNode=added.find(n=>n.kind==='mix');
  const reverbNode=added.find(n=>n.kind==='reverb');
  assert.equal(mixNode.x-reverbNode.x,-280);
  assert.equal(validateGraph(next),true);
});

test('instantiate rejects untrusted templates and target graphs without mutation',()=>{
  const graph=add(emptyGraph(),'gain');
  const before=structuredClone(graph);
  const template=captureTemplate(graph,['n1'],[{x:0,y:0}],'One');
  const bad=structuredClone(template);
  bad.graph.nodes[0].extra=true;
  assert.throws(()=>instantiateTemplate(graph,bad));
  assert.throws(()=>instantiateTemplate({nodes:[],links:[]},template));
  assert.deepEqual(graph,before);
});
