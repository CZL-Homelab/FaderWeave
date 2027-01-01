// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { interviewMix } from '../apps/studio/interview.mjs';
import { compareListeners, listenerComparison, listenerRoutes } from '../apps/studio/listener-routes.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
const open=mix=>{mix.edges.forEach(edge=>{edge.enabled=true;});return mix;};
const differs=(a,b)=>a.send!==b.send||a.reason!==b.reason||a.levels[0]!==b.levels[0]||a.levels[1]!==b.levels[1]||a.isolation!==b.isolation;
test('the same output, an unknown output or an invalid matrix cannot be compared',()=>{
  const mix=open(interviewMix());
  assert.equal(compareListeners(mix,'bus.A1','bus.A1'),null);
  assert.equal(compareListeners(mix,'bus.A1','bus.none'),null);
  assert.equal(compareListeners(mix,'bus.A1','not-a-bus'),null);
  assert.equal(compareListeners(null,'bus.A1','bus.A2'),null);
  const broken=interviewMix(); broken.edges[1].gain=13;
  assert.equal(compareListeners(broken,'bus.A1','bus.A2'),null);
});
test('each side repeats its listener row and flags only differing columns',()=>{
  const mix=open(studioMix(4,3,true)), before=structuredClone(mix);
  const {trial,rows}=compareListeners(mix,'bus.A1','bus.A2');
  const left=listenerRoutes(mix,'bus.A1'), right=listenerRoutes(mix,'bus.A2');
  assert.equal(trial,false); assert.equal(rows.length,4);
  for (const [i,row] of rows.entries()) {
    assert.deepEqual(Object.keys(row).sort(),['changed','id','left','right']);
    assert.equal(row.id,left.rows[i].id); assert.deepEqual(row.left,left.rows[i]); assert.deepEqual(row.right,right.rows[i]);
    assert.equal(row.changed,differs(row.left,row.right));
  }
  assert.deepEqual(mix,before);
  const match=listenerComparison({mix,t:key=>key},{},'bus.A1','bus.A2',true);
  assert.match(match.html,/listenerMatch/);
  assert.doesNotMatch(match.html,/data-listener-preview/);
});
test('a private guest exclusion alone marks the two guest rows changed',()=>{
  const mix=open(interviewMix());
  const {trial,rows}=compareListeners(mix,'bus.A3','bus.A4');
  assert.equal(trial,true); assert.deepEqual(rows.map(r=>r.changed),[false,true,true,false,false]);
  assert.deepEqual([rows[1].left.isolation,rows[1].right.isolation],['listenerSelf','listenerKeep']);
  assert.deepEqual([rows[2].left.isolation,rows[2].right.isolation],['listenerKeep','listenerSelf']);
  for (const row of rows.filter(r=>r.changed)) {
    assert.equal(row.left.send,row.right.send); assert.equal(row.left.reason,row.right.reason);
    assert.deepEqual(row.left.levels,row.right.levels);
  }
});
test('a very weak send stays open and counts as a change',()=>{
  const mix=open(studioMix(3,2,true)); mix.inputs[0].gain=-20; mix.edges[1].gain=-59;
  const [row]=compareListeners(mix,'bus.A1','bus.A2').rows;
  assert.equal(row.left.reason,'open'); assert.equal(row.right.reason,'open');
  assert.equal(row.right.send,-59); assert.notEqual(row.left.send,-59);
  assert.ok(row.right.levels.every(v=>v>0&&v<0.01),'a weak send is not off');
  assert.equal(row.changed,true);
});
test('an output mute flags every row while an input mute keeps both sides equal',()=>{
  const cut=open(studioMix(3,2,true)); cut.buses[0].mute=true;
  for (const row of compareListeners(cut,'bus.A1','bus.A2').rows) {
    assert.deepEqual(row.left.levels,[0,0]); assert.ok(row.right.levels.some(v=>v>0));
    assert.equal(row.changed,true);
  }
  const quiet=open(studioMix(3,2,true)); quiet.inputs[1].mute=true;
  const rows=compareListeners(quiet,'bus.A1','bus.A2').rows;
  assert.equal(rows[1].left.reason,'muted'); assert.deepEqual(rows[1].left.levels,[0,0]);
  assert.deepEqual(rows[1].left,rows[1].right);
  for (const row of rows) assert.equal(row.changed,false);
});
test('a comparison previews once without compiling the graph twice',()=>{
  const mix=open(interviewMix()); let reads=0; const racks=mix.racks;
  Object.defineProperty(mix,'racks',{configurable:true,enumerable:true,get(){reads+=1;return racks;}});
  const {rows}=compareListeners(mix,'bus.A1','bus.A3');
  assert.equal(reads,1); assert.equal(rows.length,mix.inputs.length);
  const {html}=listenerComparison({mix,t:key=>key},{},'bus.A1','bus.A2',true);
  assert.match(html,/data-listener-pair="in4"[\s\S]*listenerRisk/);
});
test('a hidden send difference survives equal zeros and the filter keeps equal warnings',()=>{
  const mix=open(studioMix(4,2,true));
  mix.inputs[0].mute=true;
  mix.edges[1].gain=-12;
  for (const row of [...mix.inputs,...mix.buses]) row.alias='Same <img>';
  const model={mix,t:key=>key,unavailable:new Set(['in2'])};
  const before=structuredClone(mix);
  const {rows}=compareListeners(mix,'bus.A1','bus.A2');
  assert.deepEqual(rows[0].left.levels,rows[0].right.levels);
  assert.deepEqual(rows.map(row=>row.changed),[true,false,false,false]);
  const filtered=state=>listenerComparison(model,state,'bus.A1','bus.A2',true);
  const {summary,html}=filtered({});
  assert.match(summary,/1 \/ 4 .* 1$/);
  assert.match(html,/data-listener-pair="in1"/);
  assert.match(html,/data-listener-pair="in2"[\s\S]*pathLost/);
  assert.doesNotMatch(html,/<img>|data-listener-pair="in[34]"|probe0|null1/);
  assert.match(html,/Same &lt;img&gt;/);
  assert.equal(filtered({error:'missingDevice'}).html.match(/data-listener-pair=/g).length,4);
  assert.deepEqual(mix,before);
});
