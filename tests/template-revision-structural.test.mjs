// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { compareRevisions, compareRevisionsStructural, filterRevision, validateGroup }
  from '../apps/studio/template-revisions.mjs';

const part=(nodes,links,extra={})=>({x:0,y:0,...extra,graph:{nodes,links},
  styles:nodes.map(()=>({})),sizes:nodes.map(()=>null)});
const group=(parts,style={})=>({version:1,name:'Dry',parts,style});
const gain=(id,value,x=0)=>({id,kind:'gain',x,y:0,values:[value],bypass:false});
const mix=(id)=>({id,kind:'mix',x:80,y:0,values:[-6,-6],bypass:false});
const note=(id,text='Dry',x=0)=>({id,kind:'note',x,y:240,values:[],bypass:false,text});
const pan=(id)=>({id,kind:'pan',x:0,y:0,values:[0],bypass:false});
const basic=()=>group([part([gain('n1',-3),mix('n2'),note('n3')],
  [{from:'n1',to:'n2',port:0}])]);

test('renumbered capture with same structure matches every node and reports no change',()=>{
  const left=basic(), right=group([part([note('n9'),mix('n4'),gain('n7',-3)],
    [{from:'n7',to:'n4',port:0}])]);
  assert.deepEqual(compareRevisionsStructural(left,right),{
    fields:[],wires:[],ambiguous:[],
    matches:[
      {part:1,before:'n1',after:'n7',kind:'gain'},
      {part:1,before:'n2',after:'n4',kind:'mix'},
      {part:1,before:'n3',after:'n9',kind:'note'}]});
});

test('renumbered nodes still report real parameter and layout changes on the matched pair',()=>{
  const left=basic(), right=group([part([note('n9','Wet',120),mix('n4'),gain('n7',-9)],
    [{from:'n7',to:'n4',port:0}])]);
  const {fields,wires,matches,ambiguous}=compareRevisionsStructural(left,right);
  assert.deepEqual(wires,[]); assert.deepEqual(ambiguous,[]);
  assert.equal(matches.length,3);
  assert.deepEqual(fields.map(f=>[f.field,f.before,f.after,f.id,f.matchedId]),[
    ['values',[-3],[-9],'n1','n7'],['text','Dry','Wet','n3','n9'],['x',0,120,'n3','n9']]);
});

test('dual-path gains are told apart by the mix input port, not by order or coordinates',()=>{
  const left=group([part([gain('n1',-3),gain('n2',-12),mix('n3')],
    [{from:'n1',to:'n3',port:0},{from:'n2',to:'n3',port:1}])]);
  const right=group([part([mix('n8'),gain('n6',-9,0),gain('n5',-3,0)],
    [{from:'n6',to:'n8',port:1},{from:'n5',to:'n8',port:0}])]);
  const {fields,wires,ambiguous}=compareRevisionsStructural(left,right);
  assert.deepEqual(wires,[]); assert.deepEqual(ambiguous,[]);
  // Only the B-path gain changed, although both are gains with new IDs.
  assert.deepEqual(fields.map(f=>[f.id,f.matchedId,f.before,f.after]),
    [['n2','n6',[-12],[-9]]]);
});

test('indistinguishable isolated duplicates are ambiguous, never guessed from values or order',()=>{
  const left=group([part([gain('n1',-3),gain('n2',-6)],[])]);
  const right=group([part([gain('n4',-6),gain('n5',-3)],[])]);
  const result=compareRevisionsStructural(left,right);
  assert.deepEqual(result.fields,[]); assert.deepEqual(result.wires,[]);
  assert.deepEqual(result.matches,[]);
  assert.deepEqual(result.ambiguous,[{part:1,kind:'gain',before:['n1','n2'],after:['n4','n5']}]);
  // Swapping which value sits where must not manufacture a change either.
  const swapped=group([part([gain('n4',-9),gain('n5',-6)],[])]);
  assert.deepEqual(compareRevisionsStructural(left,swapped).fields,[]);
});

test('same-text notes are not identified by their label or position',()=>{
  const left=group([part([note('n1','Same',0),note('n2','Same',400)],[])]);
  const right=group([part([note('n7','Same',900),note('n8','Changed',0)],[])]);
  const {fields,ambiguous}=compareRevisionsStructural(left,right);
  assert.deepEqual(fields,[]); // the text change cannot be attributed safely
  assert.deepEqual(ambiguous,[{part:1,kind:'note',before:['n1','n2'],after:['n7','n8']}]);
  const single=compareRevisionsStructural(group([part([note('n1','Dry')],[])]),
    group([part([note('n3','Wet')],[])]));
  assert.deepEqual(single.fields.map(f=>[f.field,f.id,f.matchedId]),[['text','n1','n3']]);
});

test('port flip and disconnect under renumbering are wire changes, nodes still match',()=>{
  const flipped=group([part([mix('n4'),gain('n7',-3),note('n9')],
    [{from:'n7',to:'n4',port:1}])]);
  const flippedDiff=compareRevisionsStructural(basic(),flipped);
  assert.deepEqual(flippedDiff.fields,[]); assert.deepEqual(flippedDiff.ambiguous,[]);
  assert.deepEqual(flippedDiff.wires,[
    {part:1,change:'removed',from:'n1',to:'n2',port:0},
    {part:1,change:'added',from:'n7',to:'n4',port:1}]);
  const cut=group([part([mix('n4'),gain('n7',-3),note('n9')],[])]);
  const cutDiff=compareRevisionsStructural(basic(),cut);
  assert.deepEqual(cutDiff.wires,[{part:1,change:'removed',from:'n1',to:'n2',port:0}]);
  assert.equal(cutDiff.matches.length,3);
});

test('kind replacement and lone additions stay unmatched instead of borrowing a match',()=>{
  const replaced=group([part([pan('n7'),mix('n4'),note('n9')],
    [{from:'n7',to:'n4',port:0}])]);
  const {fields,matches,ambiguous}=compareRevisionsStructural(basic(),replaced);
  assert.deepEqual(ambiguous,[]); assert.deepEqual(matches.map(m=>m.before),['n2','n3']);
  assert.deepEqual(fields.map(f=>[f.field,f.id,f.before,f.after]),
    [['node','n1','gain',undefined],['node','n7',undefined,'pan']]);
  const added=group([part([gain('n1',-3),mix('n2'),note('n3'),pan('n4')],
    [{from:'n1',to:'n2',port:0}])]);
  assert.deepEqual(compareRevisionsStructural(basic(),added).fields,
    [{part:1,field:'node',before:undefined,after:'pan',id:'n4'}]);
  const sameIdKind=group([part([pan('n1'),mix('n2'),note('n3')],
    [{from:'n1',to:'n2',port:0}])]);
  assert.deepEqual(compareRevisionsStructural(basic(),sameIdKind).fields,
    [{part:1,field:'kind',before:'gain',after:'pan',id:'n1'}]);
});

test('duplicate kinds without unique topology are ambiguous by default; ID fallback needs an explicit opt-in',()=>{
  const left=group([part([gain('n1',-3),gain('n2',-6),gain('n3',-9)],
    [{from:'n1',to:'n2',port:0}])]);
  const right=group([part([gain('n1',-3),gain('n2',-6),gain('n3',-6)],[])]);
  // Coinciding IDs plus kind are not evidence: V1 has no ancestry record,
  // so an independent renumbering could reuse them, even swapping twins.
  const result=compareRevisionsStructural(left,right);
  assert.deepEqual(result.fields,[]); assert.deepEqual(result.wires,[]);
  assert.deepEqual(result.matches,[]);
  assert.deepEqual(result.ambiguous,[{part:1,kind:'gain',before:['n1','n2','n3'],after:['n1','n2','n3']}]);
  const assumed=compareRevisionsStructural(left,right,{assumeSameCapture:true});
  assert.deepEqual(assumed.wires,[{part:1,change:'removed',from:'n1',to:'n2',port:0}]);
  assert.deepEqual(assumed.fields.map(f=>[f.id,f.field,f.before,f.after]),
    [['n3','values',[-9],[-6]]]);
  assert.deepEqual(assumed.matches.map(m=>[m.before,m.after,m.by]),
    [['n1','n1','id'],['n2','n2','id'],['n3','n3','id']]);
  assert.deepEqual(assumed.ambiguous,[]);
  assert.throws(()=>compareRevisionsStructural(left,right,{assumeSameCapture:'yes'}));
  assert.throws(()=>compareRevisionsStructural(left,right,{other:true}));
});

test('by-ID comparison remains the explicit legacy behaviour, structural mode is read-only',()=>{
  const renumbered=group([part([note('n9'),mix('n4'),gain('n7',-3)],
    [{from:'n7',to:'n4',port:0}])]);
  // ID mode still pairs by local ID and reports the renumbering as churn.
  assert.ok(compareRevisions(basic(),renumbered).fields.some(f=>f.field==='node'));
  assert.deepEqual(compareRevisions(basic(),renumbered), compareRevisions(basic(),renumbered));
  const left=basic(), right=renumbered;
  const saved=structuredClone([left,right]);
  const result=compareRevisionsStructural(left,right);
  result.matches[0].before='nX'; result.fields.push({part:1});
  assert.deepEqual([left,right],saved);
});

test('structural mode validates both V1 inputs and keeps sections positional',()=>{
  for (const patch of [t=>t.version=2, t=>t.parts[0].graph.links[0].to='src',
    t=>t.parts[0].styles.pop()]) {
    const invalid=basic(); patch(invalid);
    assert.throws(()=>compareRevisionsStructural(invalid,basic()));
    assert.throws(()=>compareRevisionsStructural(basic(),invalid));
  }
  const left=group([part([gain('n1',-3)],[]),part([gain('n1',-3),mix('n2')],
    [{from:'n1',to:'n2',port:0}])]);
  const right=group([part([gain('n9',-3)],[]),part([mix('n8'),gain('n6',-9)],
    [{from:'n6',to:'n8',port:0}])]);
  const {fields,matches}=compareRevisionsStructural(left,right);
  assert.deepEqual(fields.map(f=>[f.part,f.id,f.matchedId,f.field]),
    [[2,'n1','n6','values']]);
  assert.deepEqual(matches.map(m=>[m.part,m.before,m.after]),[[1,'n1','n9'],[2,'n1','n6'],[2,'n2','n8']]);
  // Dropping a section still reports the section and its nodes, as before.
  const dropped=compareRevisionsStructural(left,group([part([gain('n9',-3)],[])]));
  assert.ok(dropped.fields.some(f=>f.field==='section' && f.part===2));
  assert.ok(dropped.fields.some(f=>f.field==='node' && f.part===2));
});

test('filterRevision keeps structural matches and ambiguity scoped by part',()=>{
  const left=group([part([gain('n1',-3),gain('n2',-6)],[]),
    part([gain('n1',-3),mix('n2')], [{from:'n1',to:'n2',port:0}])]);
  const right=group([part([gain('n4',-6),gain('n5',-3)],[]),
    part([mix('n8'),gain('n6',-3)], [{from:'n6',to:'n8',port:0}])]);
  const diff=compareRevisionsStructural(left,right);
  assert.deepEqual(filterRevision(diff),diff);
  const second=filterRevision(diff,2);
  assert.deepEqual(second.ambiguous,[]); assert.equal(second.matches.length,2);
  assert.deepEqual(filterRevision(diff,1).ambiguous,
    [{part:1,kind:'gain',before:['n1','n2'],after:['n4','n5']}]);
  assert.deepEqual(filterRevision(diff,1,true).ambiguous.length,1);
});

test('missing section in structural mode reports the section, its nodes and wires',()=>{
  const left=group([part([gain('n1',-3)],[]),part([gain('n1',-3),mix('n2')],
    [{from:'n1',to:'n2',port:0}])]);
  const dropped=compareRevisionsStructural(left,group([part([gain('n9',-3)],[])]));
  assert.deepEqual(dropped.fields,[
    {part:2,field:'section',before:true,after:false},
    {part:2,field:'node',before:'gain',after:undefined,id:'n1'},
    {part:2,field:'node',before:'mix',after:undefined,id:'n2'}]);
  assert.deepEqual(dropped.wires,[{part:2,change:'removed',from:'n1',to:'n2',port:0}]);
  assert.deepEqual(dropped.matches,[{part:1,before:'n1',after:'n9',kind:'gain'}]);
  assert.deepEqual(dropped.ambiguous,[]);
  const grown=compareRevisionsStructural(group([part([gain('n9',-3)],[])]),left);
  assert.deepEqual(grown.fields.map(f=>[f.part,f.field,f.before,f.after]),[
    [2,'section',false,true],[2,'node',undefined,'gain'],[2,'node',undefined,'mix']]);
  assert.deepEqual(grown.wires,[{part:2,change:'added',from:'n1',to:'n2',port:0}]);
});

test('disconnecting the only wired gain among duplicates loses its identity conservatively',()=>{
  const left=group([part([gain('n1',-3),gain('n2',-6),gain('n3',-9),mix('n4')],
    [{from:'n3',to:'n4',port:0}])]);
  const right=group([part([mix('n8'),gain('n7',-9),gain('n6',-6),gain('n5',-3)],[])]);
  const result=compareRevisionsStructural(left,right);
  // After the disconnect every gain is isolated, so no gain is claimed and
  // the lost wire is not attributed either: guessing would be exactly the
  // false certainty this mode exists to avoid.
  assert.deepEqual(result.wires,[]);
  assert.deepEqual(result.fields,[]);
  assert.deepEqual(result.matches.map(m=>[m.before,m.after]),[['n4','n8']]);
  assert.deepEqual(result.ambiguous,[{part:1,kind:'gain',before:['n1','n2','n3'],after:['n5','n6','n7']}]);
});

test('filterRevision preserves by:id matches and ambiguity under part and layout filters',()=>{
  const left=group([part([gain('n1',-3),gain('n2',-6),gain('n3',-9)],
    [{from:'n1',to:'n2',port:0}])]);
  const right=group([part([gain('n1',-3),gain('n2',-6),gain('n3',-6)],[])]);
  const diff=compareRevisionsStructural(left,right,{assumeSameCapture:true});
  assert.deepEqual(filterRevision(diff).matches,diff.matches);
  assert.deepEqual(filterRevision(diff,1).matches.map(m=>[m.before,m.by]),
    [['n1','id'],['n2','id'],['n3','id']]);
  assert.deepEqual(filterRevision(diff,2),{fields:[],wires:[],matches:[],ambiguous:[]});
  assert.deepEqual(filterRevision(diff,1,true).matches.length,3);
});

// At the V1 ceiling (validateGraph allows 16 processors plus 12 notes,
// i.e. 28 nodes in a template) the joint colour refinement must stay
// integer-bounded: no nested-string signatures, at most the total node
// count of rounds, O(V+E) work per round.
function renumbered(nodes,links,reverse=true) {
  const order=reverse?[...nodes].reverse():nodes;
  const map=new Map(order.map((node,i)=>[node.id,'n'+(i+1)]));
  return {
    nodes:order.map(node=>({...node,id:map.get(node.id)})),
    links:links.map(link=>({from:map.get(link.from),to:map.get(link.to),port:link.port}))
  };
}
function fork28() {
  const nodes=[], links=[];
  for (let i=1;i<=8;i++) nodes.push(gain('n'+i,-i));
  for (let i=9;i<=16;i++) nodes.push(mix('n'+i));
  for (let i=17;i<=28;i++) nodes.push(note('n'+i,'Note '+i,i*10));
  for (let i=1;i<=7;i++) links.push({from:'n'+i,to:'n'+(i+1),port:0});
  for (let i=9;i<=16;i++) links.push({from:'n8',to:'n'+i,port:0},{from:'n1',to:'n'+i,port:1});
  return part(nodes,links);
}
test('28 nodes renumbered: chain gains matched by refined colour, identical mixes and notes ambiguous, bounded time',()=>{
  const left=group([fork28()]);
  const {nodes,links}=renumbered(left.parts[0].graph.nodes,left.parts[0].graph.links);
  const right=part(nodes,links);
  assert.equal(right.graph.nodes.length,28); assert.equal(right.graph.links.length,23);
  const start=performance.now();
  const result=compareRevisionsStructural(left,group([right]));
  const elapsed=performance.now()-start;
  assert.ok(elapsed<2000,'refinement must stay bounded, took '+elapsed.toFixed(1)+'ms');
  assert.deepEqual(result.fields,[]); assert.deepEqual(result.wires,[]);
  assert.equal(result.matches.length,8);
  assert.deepEqual(result.matches.map(m=>m.kind),Array(8).fill('gain'));
  assert.deepEqual(result.ambiguous.map(e=>[e.kind,e.before.length,e.after.length]),
    [['mix',8,8],['note',12,12]]);
  // A real change on a chain gain is still attributed after renumbering.
  const changed=structuredClone(right);
  changed.graph.nodes.find(n=>n.kind==='gain').values[0]=-42;
  const diff=compareRevisionsStructural(left,group([changed]));
  assert.equal(diff.fields.length,1); assert.equal(diff.fields[0].field,'values');
});

test('different node counts do not shift joint colours: dropping a mix keeps chain gains matched',()=>{
  const left=group([fork28()]);
  const {nodes,links}=renumbered(left.parts[0].graph.nodes,left.parts[0].graph.links);
  let keptMixes=0;
  const fewer=nodes.filter(n=>n.kind!=='mix' || ++keptMixes<=7);
  const kept=new Set(fewer.map(n=>n.id));
  const right=part(fewer,links.filter(l=>kept.has(l.from)&&kept.has(l.to)));
  assert.equal(right.graph.nodes.length,27);
  const result=compareRevisionsStructural(left,group([right]));
  assert.equal(result.matches.length,8);
  assert.deepEqual(result.fields,[]); assert.deepEqual(result.wires,[]);
  assert.deepEqual(result.ambiguous.map(e=>[e.kind,e.before.length,e.after.length]),
    [['mix',8,7],['note',12,12]]);
  // Dropping a unique-kind node is a plain removal, not ambiguity.
  const single=compareRevisionsStructural(basic(),group([part([gain('n1',-3),mix('n2')],
    [{from:'n1',to:'n2',port:0}])]));
  assert.deepEqual(single.fields,[{part:1,field:'node',before:'note',after:undefined,id:'n3'}]);
});
