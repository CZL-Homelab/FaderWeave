// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { assignRacks, catalog, compileGraph, createNode, emptyGraph, makePreset, presets, rackPositions, validateGraph, withRecorder, withoutRecorder, arrange } from '../packages/routes/workflow.mjs';
import { configure, loadScene, plan, readScenes, saveScene, studioMix, testMix } from '../packages/routes/studio.mjs';
import { trace } from '../packages/routes/mix.mjs';

function insert(graph,kind) {
  const node=createNode(graph,kind,20,20);
  graph.nodes.push(node);
  const last=graph.links.find(link=>link.to==='out');
  graph.links.push({from:last.from,to:node.id,port:0});
  last.from=node.id;
  return node;
}
test('serial, split, dry, mute, partial mixer and layout preserve signal order',()=>{
  const g=makePreset('parallel');
  const desired=[['highpass',0,0,110],['softclip',1,0,8],['mix',0,2,-3,-12]];
  assert.deepEqual(compileGraph(g),desired);
  g.nodes.reverse();
  g.links.reverse();
  assert.deepEqual(compileGraph(arrange(g)),desired);
  for(const p of presets) assert.equal(validateGraph(makePreset(p.id)),true);
  const mixer=g.nodes.find(n=>n.kind==='mix');
  mixer.bypass=true;
  assert.deepEqual(compileGraph(g),[]);
  mixer.bypass=false;
  g.links=g.links.filter(e=>e.port!==1);
  assert.deepEqual(compileGraph(g),[['mix',0,0,-3,-60]]);
  mixer.values[0]=-60;
  assert.deepEqual(compileGraph(g),[['silence',0,0]]);
  g.links=[];
  assert.deepEqual(compileGraph(g),[['silence',0,0]]);
  g.bypass=true;
  assert.deepEqual(compileGraph(g),[]);
});

test('rackPositions attributes each emitted node to its compiled rack index',()=>{
  const g=emptyGraph();
  const first=insert(g,'gain'), comp=insert(g,'compressor'), second=insert(g,'compressor');
  const positions=rackPositions(g);
  assert.equal(positions.get(first.id),0);
  assert.equal(positions.get(comp.id),1);
  assert.equal(positions.get(second.id),2);
  assert.deepEqual([...positions.values()],compileGraph(g).map((_,i)=>i));
  // A bypassed compressor leaves the rack and every later index shifts.
  comp.bypass=true;
  assert.equal(rackPositions(g).has(comp.id),false);
  assert.equal(rackPositions(g).get(second.id),1);
  comp.bypass=false;
  // A muted node and a graph-wide bypass emit nothing at all.
  comp.muted=true;
  assert.equal(rackPositions(g).has(comp.id),false);
  comp.muted=false;
  g.bypass=true;
  assert.equal(rackPositions(g).size,0);
  assert.equal(compileGraph(g).length,0);
});
test('every palette effect validates bounded parameters and compiles without presentation data',()=>{
  for (const [kind,spec] of Object.entries(catalog)) {
    if(kind==='note') continue;
    const g=emptyGraph(), n=insert(g,kind);
    assert.equal(compileGraph(g)[0][0],kind);
    for (const [i,p] of spec.params.entries()) {
      for (const value of [p.min,p.max]) {
        n.values[i]=value;
        assert.equal(validateGraph(g),true);
      }
      for (const value of [p.min-1,p.max+1,NaN,Infinity,'1',null]) {
        n.values[i]=value;
        assert.throws(()=>compileGraph(g));
      }
      n.values[i]=p.initial;
    }
    n.bypass=true;
    assert.deepEqual(compileGraph(g),[]);
  }
});
test('annotations, islands and coordinates stay out of the native program',()=>{
  const mix=studioMix(4,2,true);
  const graph=makePreset('voice');
  const note=createNode(graph,'note',180,70);
  note.text='Private caption\n<canvas> & "line"';
  graph.nodes.push(note);
  const detached=createNode(graph,'gain',300,40);
  graph.nodes.push(detached);
  assignRacks(mix,{'in2:A1':graph,'bus.A2':makePreset('parallel')});
  const before=plan(mix);
  assert.equal(before.racks[0][2].length,3);
  assert.equal(before.racks[1][0],-1);
  assert.doesNotMatch(JSON.stringify(before),/caption|note|canvas|bypass|links/);
  assert.deepEqual(arrange(graph).nodes.find(n=>n.kind==='note'),note);
  mix.racks['in2:A1'].nodes.find(n=>n.kind==='note').text='Edited privately';
  assert.deepEqual(plan(mix),before);
});
test('six independently editable EQ bands, bounded echo memory and safe dry comparison',()=>{
  assert.deepEqual(compileGraph(makePreset('sixband')).map(step=>step[0]),
    ['lowshelf','eq','eq','eq','eq','highshelf']);
  const mix=studioMix(4,4,true);
  const racks=Object.fromEntries(mix.edges.slice(0,8).map(e=>[e.id,makePreset('room')]));
  assignRacks(mix,racks);
  const before=plan(mix);
  assert.equal(before.racks.length,8);
  assert.throws(()=>assignRacks(mix,{...racks,[mix.edges[8].id]:makePreset('echo')}));
  assert.deepEqual(plan(mix),before);
  for (const rack of Object.values(racks)) rack.bypass=true;
  assignRacks(mix,racks);
  assert.equal(plan(mix).racks,undefined);
});
test('two-tap echo and short convolution stay local to their inserts and share the history limit',()=>{
  const mix=studioMix(4,4);
  const send=emptyGraph(), bus=emptyGraph();
  const echo=insert(send,'dualEcho'), room=insert(bus,'shortIR');
  assert.deepEqual(compileGraph(send),[['dualEcho',0,0,120,210,30,15,20]]);
  assert.deepEqual(compileGraph(bus),[['shortIR',0,0,18]]);
  echo.values=[20,500,0,45,100];
  room.values=[100];
  const racks={'in1:A1':send,'bus.A2':bus};
  assignRacks(mix,racks);
  assert.deepEqual(plan(mix).racks,[[0,0,compileGraph(send)],[-1,1,compileGraph(bus)]]);
  const saved=saveScene(mix,'Space');
  assert.deepEqual(loadScene(saved).racks,mix.racks);
  saved.racks['bus.A2'].nodes.at(-1).path='untrusted.wav';
  assert.deepEqual(readScenes(JSON.stringify([saved])),[]);
  for(const edge of mix.edges.slice(1,7)) racks[edge.id]=makePreset('room');
  assignRacks(mix,racks);
  for(const extra of [send,bus]) {
    extra.bypass=true;
    assert.throws(()=>assignRacks(mix,{...racks,'bus.A3':extra}));
    extra.bypass=false;
  }
  assert.equal(plan(mix).racks.length,8);
  echo.values[4]=room.values[0]=0;
  assignRacks(mix,{'in1:A1':send,'bus.A2':bus});
  assert.equal(plan(mix).racks,undefined);
  const chain=emptyGraph();
  insert(chain,'gain').values=[-3];
  insert(chain,'shortIR').values=[0];
  insert(chain,'dualEcho').values[4]=0;
  insert(chain,'invert');
  assert.deepEqual(compileGraph(chain),[['gain',0,0,-3],['invert',1,0]]);
  chain.links=chain.links.filter(link=>link.from!=='src');
  assert.deepEqual(compileGraph(chain),[['silence',0,0]]);
  echo.values[4]=room.values[0]=100;
  echo.bypass=room.bypass=true;
  assignRacks(mix,{'in1:A1':send,'bus.A2':bus});
  assert.equal(plan(mix).racks,undefined);
});
test('invalid topology, cycles including islands, illegal ports and excessive graphs are rejected',()=>{
  const g=makePreset('voice');
  const fail=mutate=>{ const next=structuredClone(g); mutate(next); assert.throws(()=>validateGraph(next)); };
  fail(d=>d.links.push(d.links[0]));
  fail(d=>d.links[0].port=1);
  fail(d=>d.nodes[0].x=NaN);
  fail(d=>d.nodes.push(d.nodes[0]));
  fail(d=>d.nodes[2].kind='constructor');
  fail(d=>d.nodes[2].kind='execute');
  fail(d=>d.nodes[2].type='unknown');
  fail(d=>d.links[0].from='out');
  fail(d=>d.links[0].from='n3');
  fail(d=>d.links[0].to='src');
  fail(d=>d.links[0].to='missing');
  fail(d=>{const n=createNode(d,'note',10,10);d.nodes.push(n);d.links[0].from=n.id;});
  fail(d=>{const n=createNode(d,'note',10,10);n.text='x'.repeat(641);d.nodes.push(n);});
  fail(d=>{for(let i=0;i<14;i++) insert(d,'mono');});
  const mix=studioMix(8,8,true);
  assert.throws(()=>assignRacks(mix,{'in2:A9':g}));
  assert.throws(()=>assignRacks(mix,Object.fromEntries(mix.edges.slice(0,17).map(e=>[e.id,g]))));
  for(let i=0;i<13;i++) insert(g,'mono');
  assert.throws(()=>assignRacks(mix,Object.fromEntries(mix.edges.slice(0,5).map(e=>[e.id,g]))));
  assert.equal(mix.racks,undefined);
});
test('closed FX cuts only its send or bus in both the route projection and native matrix',()=>{
  const mix=studioMix(4,2,true);
  const graph=emptyGraph();
  graph.links=[];
  assignRacks(mix,{'in2:A1':graph});
  const paths=trace(mix);
  assert.equal(paths.find(p=>p.id==='in2:A1').reason,'fxClosed');
  assert.ok(paths.find(p=>p.id==='in3:A1').open);
  assert.deepEqual(plan(mix).sends[2],[0,0]);
  assignRacks(mix,{'bus.A1':graph});
  assert.equal(trace(mix).filter(p=>p.bus.code==='A1'&&p.open).length,0);
  assert.ok(trace(mix).some(p=>p.bus.code==='A2'&&p.open));
  graph.bypass=true;
  assignRacks(mix,{'bus.A1':graph});
  mix.inputs[1].mute=true;
  assert.deepEqual(plan(mix).sends[2],[0,0]);
  assert.ok(trace(mix).find(p=>p.id==='in3:A1').open);
});
test('scene and silent probe retain FX and notes, bound sends expire on device change and process save',()=>{
  const mix=studioMix(2,1);
  const graph=makePreset('voice');
  graph.nodes.push({...createNode(graph,'note',40,500),text:'Pad cue',color:'blue'});
  assignRacks(mix,{'in1:A1':graph,'bus.A1':makePreset('headphones')});
  const trial=testMix(mix);
  assert.ok(trial.probe && trial.edges[0].enabled);
  assert.equal(plan(trial).racks.length,2);
  const payload=saveScene(mix,'saved');
  const loaded=loadScene(payload);
  assert.deepEqual(loaded.racks,mix.racks);
  payload.racks['bus.A1'].nodes[2].values=[9000];
  assert.equal(readScenes(JSON.stringify([payload])).length,0);
  const device=(prefix,c)=>({target:prefix+':'+c.repeat(64)});
  const out=device('o','c');
  const first=configure(loaded,[device('i','a'),{target:''}],[out]);
  assert.deepEqual(first.racks,mix.racks);
  const second=configure(first,[device('i','b'),{target:''}],[out]);
  assert.deepEqual(Object.keys(second.racks),['bus.A1']);
  first.inputs[0].target='a:100:200';
  assert.deepEqual(Object.keys(saveScene(first,'app').racks),['bus.A1']);
  assert.equal(loadScene(saveScene(studioMix(),'old')).racks,undefined);
});

test('post-limiter recorder persists only a bus tap and cannot change a signal plan',()=>{
  const g=makePreset('room'), tapped=withRecorder(g);
  const mix=studioMix(4,2);
  assert.deepEqual(withRecorder(tapped),tapped);
  assert.deepEqual(withoutRecorder(tapped),g);
  assert.deepEqual(compileGraph(arrange(tapped)),compileGraph(g));
  assert.throws(()=>assignRacks(mix,{'in2:A1':tapped}));
  for (const change of [
    x=>x.links.pop(), x=>x.links.at(-1).from='src',
    x=>x.links.at(-1).port=1, x=>x.links[0].from='rec',
    x=>x.nodes.at(-1).path='private.wav', x=>x.nodes.at(-1).armed=true,
    x=>x.nodes.push({...x.nodes.at(-1),id:'n98'})
  ]) {
    const bad=structuredClone(tapped);
    change(bad);
    assert.throws(()=>assignRacks(mix,{'bus.A1':bad}));
  }
  assignRacks(mix,{'bus.A1':g});
  const previous=plan(mix);
  assignRacks(mix,{'bus.A1':tapped});
  assert.deepEqual(plan(mix),previous);
  assert.deepEqual(loadScene(saveScene(mix,'take')).racks['bus.A1'],tapped);
});
