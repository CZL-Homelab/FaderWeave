// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { containsCenter, containsRect, overlapBounding, recomputeInsideNodes } from '../third_party/litegraph/groups.js';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, makePreset, rackPlan } from '../packages/routes/workflow.mjs';
import { canvasModel } from '../apps/studio/canvas-model.mjs';
import { captureGroup, validateGroup } from '../apps/studio/template-dialog.mjs';

test('LiteGraph frame membership uses centers, reroute points and whole child bounds',()=>{
  const bounds=[80,100,400,220];
  const left={boundingRect:[0,110,160,60]},right={boundingRect:[400,180,160,60]};
  const dot={pos:[80,100]},other={pos:[91,320]};
  const child={boundingRect:[80,110,380,60]},partial={boundingRect:[100,50,280,160]};
  assert.equal(containsCenter(bounds,left.boundingRect),true);
  assert.equal(containsCenter(bounds,right.boundingRect),false);
  assert.equal(overlapBounding(bounds,right.boundingRect),true);
  assert.equal(containsRect(bounds,bounds),false);
  assert.deepEqual([...recomputeInsideNodes(bounds,[left,right],[dot,other],[child,partial])],[left,dot,child]);
  bounds[2]++;
  assert.equal(containsCenter(bounds,right.boundingRect),true);
});

test('multiple template paths are detached, freshly assigned and applied as a unit',()=>{
  const mix=studioMix(3,2);
  const [a,b]=mix.edges.map(e=>e.id), [c,d]=mix.buses.map(b=>b.id);
  assignRacks(mix,{[a]:makePreset('stream'),[b]:makePreset('stream')});
  const before=rackPlan(mix);
  const frames={positions:()=>[{x:410,y:404},{x:12,y:46},{x:44,y:41214}],
    styleOf:()=>({color:'#123abc',shape:'card',ignored:'x'})};
  const stored=captureGroup(new Map(Object.entries(mix.racks)),frames,
    [a+'/n1',b+'/n2',a+'/n2'],'Example',{color:'#aa9911',shape:'box'});
  const clean=validateGroup(JSON.parse(JSON.stringify(stored)));
  assert.equal(clean.parts.length,2);
  assert.equal(clean.parts[0].x,32);
  assert.equal(clean.parts[0].y,358);
  assert.equal(clean.parts[0].graph.nodes[1].y,40810);
  assert.deepEqual(clean.parts[0].styles[0],{color:'#123abc',shape:'card'});
  assert.equal(JSON.stringify(clean).includes(a+'/n1'),false);
  assert.throws(()=>validateGroup({...clean,devices:[]}));
  assert.throws(()=>validateGroup({...clean,parts:[{...clean.parts[0],x:Infinity}]}));
  const parts=clean.parts.map(({graph})=>({version:1,name:clean.name,graph}));
  let count=0,locked=d;
  const owner=canvasModel({model:{mix,positions:new Map()},apply:fn=>{fn();count++;},
    recorder:{allowed:key=>key!==locked}});
  const load=(ids,items=parts)=>owner.change('template',ids,{parts:items});
  assert.equal(load([c,d]),false);
  assert.equal(count,0);
  assert.deepEqual(Object.keys(mix.racks),[a,b]);
  locked=null;
  assert.equal(load([c,c]),false);
  assert.equal(load([c,'unknown']),false);
  assert.equal(load([c,d],[parts[0],{...parts[1],extra:'x'}]),false);
  assert.equal(count,0);
  assert.deepEqual(load([c,d]),[c+'/n1',c+'/n2',d+'/n1']);
  assert.equal(count,1);
  assert.deepEqual(mix.racks[c].links,[{from:'src',to:'out',port:0},{from:'n1',to:'n2',port:0}]);
  assert.deepEqual(rackPlan(mix),before);
});
