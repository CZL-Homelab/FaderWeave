// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { compareRevisions, filterRevision } from '../apps/studio/template-revisions.mjs';

const section=()=>({x:10,y:20,graph:{
  nodes:[
    {id:'n1',kind:'gain',x:1,y:2,values:[-3],bypass:false},
    {id:'n2',kind:'mix',x:80,y:0,values:[-6,-6],bypass:false},
    {id:'n3',kind:'note',x:0,y:240,values:[],bypass:false,text:'<b>Dry</b>'}
  ],
  links:[{from:'n1',to:'n2',port:0}]
},styles:[{shape:'box'},{color:'#123abc'},{}],sizes:[[280,134],null,null]});
const group=n=>({version:1,name:'Dry',parts:Array.from({length:n},section),style:{shape:'round'}});
const tuples=fields=>fields.map(f=>[f.part,f.id,f.field]);

test('part selects group or one section while duplicate local IDs stay separate',()=>{
  const left=group(2),right=group(2);
  right.style.shape='box'; right.parts[0].x=45;
  for (const part of right.parts) {
    part.graph.nodes[0].muted=true; part.graph.nodes[2].text='New'; part.graph.links[0].port=1;
  }
  const diff=compareRevisions(left,right),saved=structuredClone({left,right,diff});
  assert.deepEqual(filterRevision(diff),diff);
  assert.deepEqual(filterRevision(diff,0),{fields:[diff.fields[0]],wires:[]});
  assert.deepEqual(filterRevision(diff,16),{fields:[],wires:[]});
  const one=filterRevision(diff,1),two=filterRevision(diff,2);
  assert.deepEqual([tuples(one.fields),tuples(two.fields)],[[
    [1,undefined,'x'],[1,'n1','muted'],[1,'n3','text']],[
    [2,'n1','muted'],[2,'n3','text']]]);
  assert.deepEqual(one.wires.map(w=>[w.part,w.change,w.port]),[[1,'removed',0],[1,'added',1]]);
  assert.deepEqual({left,right,diff},saved);
});

test('hideLayout drops only layout fields and keeps note text, structure, params and wires',()=>{
  const left=group(3),right=group(3),p1=right.parts[0],p2=right.parts[1];
  right.style.shape='box'; p1.x=55;
  Object.assign(p1.graph.nodes[0],{x:9,y:9});
  p1.styles[0]={shape:'card',color:'#ff0000'}; p1.sizes[0]=[344,134];
  Object.assign(p1.graph.nodes[1],{bypass:true,muted:true,values:[-9,-9]});
  p1.graph.nodes[2].text='<i>Wet</i>'; p1.graph.nodes[2].color='rose'; p1.graph.links[0].port=1;
  p1.graph.nodes.push({id:'n4',kind:'gain',x:50,y:60,values:[-3],bypass:false});
  p1.styles.push({}); p1.sizes.push(null);
  p2.graph.nodes[0].kind='pan'; right.parts.pop();
  const diff=compareRevisions(left,right),saved=structuredClone({left,right,diff});
  const hidden=filterRevision(diff,null,true);
  assert.deepEqual(tuples(hidden.fields),[
    [1,'n2','bypass'],[1,'n2','muted'],[1,'n2','values'],[1,'n3','text'],[1,'n4','node'],
    [2,'n1','kind'],[3,undefined,'section'],[3,'n1','node'],[3,'n2','node'],[3,'n3','node']]);
  assert.deepEqual(hidden.wires,diff.wires);
  assert.deepEqual(filterRevision(diff,3,true),{fields:hidden.fields.slice(6),wires:[diff.wires.at(-1)]});
  assert.deepEqual({left,right,diff},saved);
});

test('layout-only diffs hide completely',()=>{
  const left=group(2),right=group(2);
  right.style.shape='box'; right.parts[0].x=45;
  Object.assign(right.parts[0].graph.nodes[0],{x:5,y:6});
  right.parts[0].styles[0]={shape:'card',color:'#ff0000'}; right.parts[1].sizes[2]=[344,134];
  const diff=compareRevisions(left,right);
  assert.ok(diff.fields.length>0);
  assert.deepEqual(filterRevision(diff,null,true),{fields:[],wires:[]});
  assert.deepEqual(filterRevision(diff,0,true),{fields:[],wires:[]});
});

test('non numeric or out of range parts throw',()=>{
  const diff=compareRevisions(group(1),group(1));
  for (const bad of [-1,17,1.5,NaN,Infinity,'','1',true,{},[]])
    assert.throws(()=>filterRevision(diff,bad));
  assert.throws(()=>filterRevision(diff,null,'false'));
  for (const good of [null,0,1,16]) assert.doesNotThrow(()=>filterRevision(diff,good));
});
