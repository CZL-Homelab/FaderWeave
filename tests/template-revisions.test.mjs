// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { compareRevisions, validateGroup } from '../apps/studio/template-revisions.mjs';
import { templateLibrary } from '../apps/studio/template-library.mjs';

function section() {
  const nodes=[
    {id:'n1',kind:'gain',x:0,y:0,values:[-3],bypass:false},
    {id:'n2',kind:'mix',x:80,y:0,values:[-6,-6],bypass:false},
    {id:'n3',kind:'note',x:0,y:240,values:[],bypass:false,text:'<b>Dry</b>'}
  ];
  return {x:0,y:0,graph:{nodes,links:[{from:'n1',to:'n2',port:0}]},
    styles:[{shape:'box'},{},{color:'#123abc'}],sizes:[[280,134],null,null]};
}
const group=()=>({version:1,name:'Dry',parts:[section(),section()],style:{shape:'round'}});

test('same local IDs in different sections stay separate, including parallel style and size arrays',()=>{
  const left=group(),right=group();
  right.name='Wet';
  const part=right.parts[1];
  part.graph.nodes.reverse();
  part.styles.reverse();
  part.sizes.reverse();
  assert.deepEqual(compareRevisions(left,right),{fields:[],wires:[]});
  part.styles[2].shape='card';
  part.sizes[2][0]=344;
  part.graph.nodes[2].muted=true;
  part.graph.nodes[0].text='New';
  part.graph.links[0].port=1;
  const saved=structuredClone([left,right]);
  const result=compareRevisions(left,right);
  assert.deepEqual(result.fields.map(f=>[f.part,f.id,f.field]),[
    [2,'n1','muted'],[2,'n1','size'],[2,'n1','style'],[2,'n3','text']
  ]);
  assert.deepEqual(result.wires,[
    {part:2,change:'removed',from:'n1',to:'n2',port:0},
    {part:2,change:'added',from:'n1',to:'n2',port:1}
  ]);
  result.fields[1].after[0]=400;
  result.fields[2].before.shape='card';
  result.wires[0].to='n9';
  assert.deepEqual([left,right],saved);
});

test('section, node, layout and type edits never infer identity from a label or a neighbouring section',()=>{
  const left=group(),right=group();
  right.style.shape='box';
  right.parts[0].x=45;
  right.parts[0].graph.nodes[0].kind='pan';
  right.parts[0].graph.nodes[2].id='n4';
  right.parts.pop();
  const {fields,wires}=compareRevisions(left,right);
  assert.deepEqual(fields.map(f=>[f.part,f.field]),[
    [0,'style'],[1,'x'],[1,'kind'],[1,'node'],[1,'node'],
    [2,'section'],[2,'node'],[2,'node'],[2,'node']
  ]);
  assert.deepEqual(fields.slice(2,5).map(f=>[f.id,f.before,f.after]),[
    ['n1','gain','pan'],['n3','note',undefined],['n4',undefined,'note']
  ]);
  assert.deepEqual(wires,[{part:2,change:'removed',from:'n1',to:'n2',port:0}]);
  assert.equal(compareRevisions(right,left).wires[0].change,'added');
});

test('both complete V1 inputs must validate before preview, without library writes',()=>{
  const original=group();
  for (const patch of [
    t=>t.version=2, t=>t.parts[1].graph.nodes[0].values[0]=100,
    t=>t.parts[1].graph.links[0].from='src', t=>t.parts[1].path='ignored',
    t=>t.parts[1].styles.pop(), t=>t.parts[1].graph.links=Array(35).fill({}),
    t=>t.parts=Array(17).fill(section()), t=>t.parts[1].graph.nodes=Array(29).fill({})
  ]) {
    const invalid=group();
    patch(invalid);
    assert.throws(()=>compareRevisions(invalid,original));
    assert.throws(()=>compareRevisions(original,invalid));
  }
  const text=JSON.stringify([{id:'a',data:validateGroup(original)},{id:'b',data:validateGroup({...group(),name:'Wet'})}]);
  const library=templateLibrary({getItem:()=>text,setItem:()=>assert.fail('read only')},validateGroup);
  const [a,b]=library.list();
  assert.deepEqual(compareRevisions(a.data,b.data),{fields:[],wires:[]});
  assert.equal(JSON.stringify(library.list()),text);
});
