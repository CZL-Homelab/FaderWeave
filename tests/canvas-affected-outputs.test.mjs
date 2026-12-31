// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { affectedOutputs, assignRacks, createNode, emptyGraph, makePreset, rackPlan, withRecorder } from '../packages/routes/workflow.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { studioMix } from '../packages/routes/studio.mjs';

const send='in2:A1', sibling='in2:B2', third='in2:B3', other='in5:A2';
// Build one synthetic rack: kind names become n1, n2, ... in order, plus links.
function rack(kinds,links,feed) {
  const graph=emptyGraph();
  graph.links=[];
  kinds.forEach((kind,index)=>graph.nodes.push(createNode(graph,kind,280*index,0)));
  for (const [from,to,port=0] of links) graph.links.push({from,to,port});
  if (feed) graph.feed=feed;
  return graph;
}
// A validated mix on the legal 8×8 matrix with the given racks assigned.
function mixWith(racks) {
  const mix=studioMix(8,8,false,'Potato');
  for (const id of Object.keys(racks)) {
    const edge=mix.edges.find(item=>item.id===id);
    if (edge) edge.enabled=true;
  }
  assignRacks(mix,racks);
  return mix;
}

test('a send fan previews its own bus and every tapped sibling bus once / 发送 fan 预览本总线与全部抽头兄弟总线且只计一次',()=>{
  // n1 fans into n2, which reaches the output, and n3, which only the tap reads.
  const mix=mixWith({
    [send]:rack(['gain','gain','gain'],[['src','n1'],['n1','n2'],['n1','n3'],['n2','out']]),
    [sibling]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n3'})
  });
  // The real cable objects also carry from; the preview only reads to and port.
  const targets=[{from:'n1',to:'n2',port:0},{from:'n1',to:'n3',port:0}];
  assert.deepEqual(affectedOutputs(mix,send,targets),['bus.A1','bus.B2']);
  // Bare {to,port} targets behave identically.
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n2',port:0},{to:'n3',port:0}]),['bus.A1','bus.B2']);
  // The same preview stays honest after applying the fan to the junction.
  const rewired=editCanvas(mix.racks[send],'fan',[],{from:'n1',replacement:'src',targets});
  const next=mixWith({[send]:rewired,[sibling]:mix.racks[sibling]});
  assert.deepEqual(affectedOutputs(next,send,targets),['bus.A1','bus.B2']);
});

test('the preview matches changed compiled sends and excludes an earlier tap',()=>{
  const mix=mixWith({
    [send]:rack(['mono','swap'],[['src','n1'],['n1','n2'],['n2','out']]),
    [sibling]:rack([],[['src','out']],{scope:send,from:'n2'}),
    [third]:rack([],[['src','out']],{scope:send,from:'n1'})
  });
  const targets=mix.racks[send].links.filter(link=>link.from==='n1');
  const changed=editCanvas(mix.racks[send],'fan',[],{from:'n1',replacement:'src',targets});
  const next=mixWith({...mix.racks,[send]:changed});
  const plans=m=>new Map(rackPlan(m).map(([,bus,ops])=>[m.buses[bus].id,JSON.stringify(ops)]));
  const before=plans(mix), after=plans(next);
  assert.deepEqual([...before.keys()],['bus.A1','bus.B2','bus.B3']);
  const changedBuses=[...before.keys()].filter(id=>before.get(id)!==after.get(id));
  assert.deepEqual(changedBuses,['bus.A1','bus.B2']);
  assert.deepEqual(affectedOutputs(mix,send,targets),changedBuses);
});

test('a mixer merge counts the shared bus once from both arms / 混音器 A/B 汇合两臂只计共享总线一次',()=>{
  const mix=mixWith({
    [send]:rack(['gain','gain','mix'],[['src','n1'],['src','n2'],['n1','n3',0],['n2','n3',1],['n3','out']]),
    [sibling]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n3'})
  });
  // Fan at the source: both arms merge at n3 and leave through one output.
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n1',port:0},{to:'n2',port:0}]),['bus.A1','bus.B2']);
  // Addressing the mixer ports directly reaches the same single bus.
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n3',port:0},{to:'n3',port:1}]),['bus.A1','bus.B2']);
  // One arm alone still reaches the merge and the tap behind it.
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n2',port:0}]),['bus.A1','bus.B2']);
});

test('earlier taps, untouched branches and other inputs stay out / 更早抽头、未改支路与别的输入不计入',()=>{
  // A tap earlier than the rewired cable never joins the preview.
  const earlier=mixWith({
    [send]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']]),
    [sibling]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n1'})
  });
  assert.deepEqual(affectedOutputs(earlier,send,[{to:'out',port:0}]),['bus.A1']);
  // A branch of the junction that is not in the targets stays out, with its tap.
  const branch=mixWith({
    [send]:rack(['gain','gain','gain'],[['src','n1'],['n1','n2'],['n2','out'],['n1','n3']]),
    [sibling]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n3'})
  });
  assert.deepEqual(affectedOutputs(branch,send,[{to:'n2',port:0}]),['bus.A1']);
  // A feed that crosses inputs is not the same input's tap and stays out.
  const cross=studioMix(8,8,false,'Potato');
  cross.racks={[send]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']]),
    [other]:{...emptyGraph(),feed:{scope:send,from:'n2'}}};
  assert.deepEqual(affectedOutputs(cross,send,[{to:'n2',port:0}]),['bus.A1']);
});

test('tap chains cross levels and branches without duplicates / 抽头链跨级与分叉不重复',()=>{
  const mix=mixWith({
    [send]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']]),
    [sibling]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']],{scope:send,from:'n2'}),
    [third]:rack([],[['src','out']],{scope:sibling,from:'n2'})
  });
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n2',port:0}]),['bus.A1','bus.B2','bus.B3']);
  // Two sends tapping one node both join the same preview.
  const branched=mixWith({
    [send]:rack(['gain'],[['src','n1'],['n1','out']]),
    [sibling]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n1'}),
    [third]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n1'})
  });
  assert.deepEqual(affectedOutputs(branched,send,[{to:'n1',port:0}]),['bus.A1','bus.B2','bus.B3']);
  // A diamond visits the merge once and lists every bus once.
  const diamond=mixWith({
    [send]:rack(['gain','gain','gain','mix'],[['src','n1'],['n1','n2'],['n1','n3'],['n2','n4',0],['n3','n4',1],['n4','out']])
  });
  const merged=affectedOutputs(diamond,send,[{to:'n1',port:0}]);
  assert.deepEqual(merged,['bus.A1']);
  assert.equal(new Set(merged).size,merged.length);
});

test('dead ends, drafts, recorder taps and missing racks add nothing / 断开末端、草稿、录音 tap 与缺失机架不新增目的地',()=>{
  // n2 dead-ends inside the rack, so its target reaches no output at all.
  const mix=mixWith({
    [send]:rack(['gain','gain'],[['src','n1'],['n1','out'],['src','n2']])
  });
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n2',port:0}]),[]);
  // A stale or unlinked target matches no cable and changes nothing.
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n3',port:0}]),[]);
  assert.deepEqual(affectedOutputs(mix,send,[{to:'out',port:1}]),[]); // out has no port B
  // A recorder behind the output is an observation point, never a destination.
  const busMix=mixWith({'bus.A1':withRecorder(makePreset('room'))});
  assert.deepEqual(affectedOutputs(busMix,'bus.A1',[{to:'out',port:0}]),['bus.A1']);
  assert.deepEqual(affectedOutputs(busMix,'bus.A1',[{to:'rec',port:0}]),[]);
  // An unknown scope or a mix without racks previews nothing.
  assert.deepEqual(affectedOutputs(mix,'in1:A1',[{to:'out',port:0}]),[]);
  assert.deepEqual(affectedOutputs(studioMix(8,8,false,'Potato'),send,[{to:'out',port:0}]),[]);
});

test('hidden, muted, bypassed and disabled wiring still describes the impact / 隐藏、静音、旁路与关闭接线仍描述影响范围',()=>{
  const rackA=rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']]);
  rackA.nodes.find(node=>node.id==='n1').muted=true;
  rackA.bypass=true;
  rackA.guardBypass=true;
  const mix=studioMix(8,8,false,'Potato');
  mix.edges.find(item=>item.id===send).enabled=false;
  mix.edges.find(item=>item.id===sibling).enabled=false; // A disabled send still describes its tap.
  mix.buses.find(bus=>bus.id==='bus.A1').mute=true;
  assignRacks(mix,{[send]:rackA,[sibling]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n2'})});
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n1',port:0},{to:'n2',port:0}]),['bus.A1','bus.B2']);
});

test('strict shapes, loose target objects and a read-only bounded walk / 严格形状、宽松目标对象与只读有界遍历',()=>{
  const mix=mixWith({
    [send]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']]),
    [sibling]:rack(['gain'],[['src','n1'],['n1','out']],{scope:send,from:'n2'})
  });
  assert.throws(()=>affectedOutputs(mix,send,'nope'));
  assert.throws(()=>affectedOutputs(mix,7,[]));
  assert.throws(()=>affectedOutputs(null,send,[]));
  // A minimal well-shaped mix without racks simply previews nothing.
  assert.deepEqual(affectedOutputs({buses:[],edges:[]},send,[]),[]);
  // Malformed entries are skipped; the well-formed one still previews.
  assert.deepEqual(affectedOutputs(mix,send,[null,5,'x',{to:'n2',port:0,from:'n1',label:'extra'}]),['bus.A1','bus.B2']);
  // Read-only: a frozen mix survives repeated previews unchanged.
  const freeze=value=>{
    if (value && typeof value==='object') { Object.freeze(value); for (const item of Object.values(value)) freeze(item); }
    return value;
  };
  freeze(mix);
  const before=JSON.stringify(mix);
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n2',port:0}]),['bus.A1','bus.B2']);
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n2',port:0}]),['bus.A1','bus.B2']);
  assert.equal(JSON.stringify(mix),before);
});

test('a hand-built cycle terminates on the visited set / 手工构造的环路在去重集合上终止',()=>{
  // validateGraph rejects cycles; the preview still walks a stray one exactly once.
  const mix=studioMix(8,8,false,'Potato');
  mix.racks={[send]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','n1']])};
  assert.deepEqual(affectedOutputs(mix,send,[{to:'n1',port:0}]),[]);
  // A feed ring between two sends of one input also terminates and deduplicates.
  const ring=studioMix(8,8,false,'Potato');
  ring.racks={[send]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']]),
    [sibling]:rack(['gain','gain'],[['src','n1'],['n1','n2'],['n2','out']],{scope:send,from:'n1'})};
  ring.racks[send].feed={scope:sibling,from:'n2'};
  assert.deepEqual(affectedOutputs(ring,send,[{to:'n1',port:0}]),['bus.A1','bus.B2']);
});
