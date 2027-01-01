// SPDX-License-Identifier: AGPL-3.0-only
// Offline proposals evaluated against existing Studio codecs and editors.
import assert from 'node:assert/strict';
import test from 'node:test';
import { isDeepStrictEqual } from 'node:util';
import { projection } from '../apps/studio/control.mjs';
import { reviewedDevice, sanitizeCatalog } from '../apps/studio/devices.mjs';
import { captureTemplate, instantiateTemplate, validateTemplate } from '../apps/studio/canvas-templates.mjs';
import { loadScene, plan, saveScene, studioMix } from '../packages/routes/studio.mjs';
import { compileGraph, makePreset } from '../packages/routes/workflow.mjs';

// Both sources occupy the same reviewed player slot. A capability indicates
// what the local host can offer, never a URL, transport action or consent.
function playerEntry(descriptor,source) {
  if (!descriptor || Object.getPrototypeOf(descriptor)!==Object.prototype ||
      !isDeepStrictEqual(Object.keys(descriptor).sort(),['file','https','id','kind']) ||
      descriptor.kind!=='player' || descriptor.id!=='m:player' ||
      typeof descriptor.file!=='boolean' || typeof descriptor.https!=='boolean' ||
      !['file','https'].includes(source) || !descriptor[source]) return null;
  return sanitizeCatalog([{key:descriptor.id,title:'Player'}])[0];
}

test('file and HTTPS capabilities stay outside saved scenes, plans and control views',()=>{
  const descriptor={kind:'player',id:'m:player',file:true,https:true};
  for (const patch of [{path:'example.wav'},{url:'https://example.invalid/a'},{position:1},
    {id:'in1'},{kind:'unknown'},{https:1},{file:'true'}]) {
    assert.equal(playerEntry({...descriptor,...patch},'https'),null);
  }
  assert.equal(playerEntry({...descriptor,https:false},'https'),null);
  assert.equal(playerEntry(descriptor,'stream'),null);
  const compare=source=>{
    const entry=playerEntry(descriptor,source);
    const mix=reviewedDevice(studioMix(1,1),'in1',entry);
    mix.buses[0].target='o:'+'1'.repeat(64);
    mix.edges[0].enabled=true;
    mix.inputs[0].mute=true;
    const snapshot=()=>({
      scene:saveScene(mix,'Media'),
      sends:plan(mix),
      controls:projection({mix,lang:'en',inUse:true,t:key=>key},{phase:'running',run:1})
    });
    const expected=snapshot();
    Object.assign(mix.inputs[0],{
      src:source==='file'?'synthetic.wav':'https://example.invalid/test',
      media:{descriptor,source,position:42,phase:'playing'}
    });
    const actual=snapshot();
    assert.deepEqual(actual,expected);
    const loaded=loadScene(actual.scene);
    assert.equal(loaded.inputs[0].target,'m:player');
    assert.equal(loaded.inputs[0].media,undefined);
    assert.deepEqual(plan(loaded).sends,[[0,0]]);
    assert.equal(actual.controls.rows[0].open,0);
    assert.ok(!JSON.stringify(actual.controls).includes(entry.key));
    return actual;
  };
  assert.deepEqual(compare('file'),compare('https'));
});

// Compare two revisions of a v1 template by local node ID. A format version
// is distinct from an edit revision. No upgrade is written to the library.
function previewRevision(current,candidate) {
  const before=validateTemplate(current).graph, after=validateTemplate(candidate).graph;
  const index=graph=>new Map(graph.nodes.map(node=>[node.id,node]));
  const a=index(before), b=index(after);
  const wires=graph=>graph.links.map(({from,to,port})=>[from,to,port]).sort();
  const changed=[];
  for (const id of new Set([...a.keys(),...b.keys()])) {
    const diff=changedFields(a.get(id),b.get(id));
    if (diff.length) changed.push({id,fields:diff});
  }
  return {changed,rewired:!isDeepStrictEqual(wires(before),wires(after))};
}

function changedFields(a,b) {
  if (!a || !b) return [a?'removed':'added'];
  return [...new Set([...Object.keys(a),...Object.keys(b)])]
    .filter(key=>!isDeepStrictEqual(a[key],b[key])).sort();
}

test('a v1 revision preview distinguishes wiring, settings and layout before detached placement',()=>{
  const graph=makePreset('voice'), target=makePreset('headphones');
  const current=captureTemplate(graph,['n1','n2','n3'],[{x:0,y:0},{x:80,y:0},{x:160,y:0}],'Voice');
  const before=structuredClone(current), original=structuredClone(target);
  const candidate=structuredClone(current);
  candidate.graph.nodes.reverse();
  candidate.graph.links.reverse();
  assert.deepEqual(previewRevision(current,candidate),{changed:[],rewired:false});
  Object.assign(candidate.graph.nodes[0],{values:[-6],x:240});
  candidate.graph.links.pop();
  assert.deepEqual(previewRevision(current,candidate),{
    changed:[{id:'n3',fields:['values','x']}],rewired:true
  });
  assert.throws(()=>previewRevision(current,{...candidate,version:2}));
  const first=instantiateTemplate(target,candidate);
  const second=instantiateTemplate(target,candidate);
  first.nodes[target.nodes.length].values[0]=-12;
  assert.equal(second.nodes[target.nodes.length].values[0],-6);
  assert.deepEqual(compileGraph(second),compileGraph(target));
  assert.deepEqual(target,original);
  assert.deepEqual(current,before);
});
