// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { processing } from '../apps/studio/view.mjs';
import { interviewMix } from '../apps/studio/interview.mjs';
import { translator } from '../apps/console/i18n.mjs';
import { signalMessages } from '../apps/studio/signals.mjs';
import { messages } from '../apps/studio/messages.mjs';
import { listenerRoutes, listenerTable } from '../apps/studio/listener-routes.mjs';
import { plan, studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, emptyGraph } from '../packages/routes/workflow.mjs';
import { trace } from '../packages/routes/mix.mjs';

const t=translator('en',{...messages,...signalMessages});
const allOpen=mix=>{
  mix.edges.forEach(edge=>{edge.enabled=true;});
  return mix;
};

test('a Studio output has a direct read-only listener view, including while stopped',()=>{
  const mix=interviewMix();
  for (const lang of ['zh','en']) {
    const t=translator(lang,signalMessages);
    const button=processing(mix.buses[2],t,false);
    assert.match(button,/data-action="listener-routes"[^>]*data-id="bus.A3"/);
    assert.ok(button.includes(lang==='zh'?'按听众':'By listener'));
    assert.doesNotMatch(processing(mix.inputs[2],t,true),/listener-routes/);
  }
});

test('a forced-open guest and OBS return stay in the matrix, only the private trial excludes them',()=>{
  const mix=allOpen(interviewMix());
  for (const slot of [...mix.inputs,...mix.buses]) slot.alias='Same';
  const snapshot=structuredClone(mix), before=plan(mix);
  for (const [j,bus] of mix.buses.entries()) {
    const {trial,rows}=listenerRoutes(mix,bus.id);
    assert.ok(trial);
    assert.deepEqual(rows.map(r=>r.levels),before.sends.filter((_,k)=>k%4===j));
    assert.equal(rows.filter(r=>r.reason==='open').length,5);
    assert.deepEqual(rows.filter(r=>r.isolation==='listenerSelf').map(r=>r.id),j<2?[]:['in'+j]);
    assert.equal(rows[3].isolation,j<2?'listenerRisk':'listenerReturn');
  }
  mix.edges[13].enabled=false; // No OBS send to the programme. Its return is still opaque.
  assert.equal(listenerRoutes(mix,'bus.A3').rows[3].isolation,'listenerReturn');
  mix.edges[13].enabled=true;
  assert.deepEqual(plan(mix),before);
  assert.deepEqual(mix,snapshot);
});

test('every output uses the 8×8 send order, including hidden sources, FX gates and pan extremes',()=>{
  const mix=allOpen(studioMix(8,8,true));
  mix.inputs[7].pan=-100;
  mix.inputs[6].pan=100;
  mix.inputs[1].mute=true;
  mix.inputs[2].gain=-60;
  mix.edges[31].gain=-60;
  mix.edges[47].enabled=false;
  mix.buses[0].mute=true;
  mix.buses[1].gain=-60;
  const cut=emptyGraph();
  cut.links=[];
  assignRacks(mix,{'in5:A3':cut,'bus.B3':cut});
  const paths=trace(mix), before=structuredClone(mix), expected=plan(mix);
  for (const [j,bus] of mix.buses.entries()) {
    const {trial,rows}=listenerRoutes(mix,bus.id);
    assert.equal(trial,false);
    assert.equal(rows.length,8);
    for (const [i,row] of rows.entries()) {
      const k=i*8+j;
      assert.deepEqual(row,{id:mix.inputs[i].id,send:paths[k].enabled?paths[k].gain:null,
        levels:expected.sends[k],reason:paths[k].reason,isolation:'listenerUnknown'});
    }
  }
  assert.deepEqual(mix,before);
  mix.inputs[0].solo=true;
  assert.equal(listenerRoutes(mix,'bus.B3').rows[7].reason,'otherSolo');
  assert.equal(listenerRoutes(mix,'bus.B3').rows[1].reason,'muted');
});

test('names cannot promote a physical or silent setup to Interview, and mixed returns remain opaque',()=>{
  const mix=allOpen(studioMix(5,4));
  for (const [i,item] of mix.inputs.entries()) {
    item.target=['i:'+ 'a'.repeat(64),'i:'+'b'.repeat(64),'a:42:3','l:'+'d'.repeat(64),'m:player'][i];
    item.alias='<b>Guest phone</b>';
    item.src='Same & same';
  }
  mix.buses[2].target='o:'+'c'.repeat(64);
  mix.buses[2].alias='Phone monitor';
  mix.inputs[0].gain=-40;
  mix.edges[2].gain=-30;
  mix.inputs[0].pan=100;
  const {trial,rows}=listenerRoutes(mix,'bus.A3');
  assert.equal(trial,false);
  assert.deepEqual(rows.map(r=>r.isolation),['listenerUnknown','listenerUnknown','listenerWhole','listenerWhole','listenerUnknown']);
  const output=listenerTable({mix,t,unavailable:new Set(['in1']),switching:'in2'},
    {apps:{2:{waiting:true}},hold:{slot:4,closed:true,label:'holdShut'}},'bus.A3');
  for (const key of ['listenerUnverified','listenerWhole','pathLost','pathChanging','appPaused','holdShut'])
    assert.ok(output.includes(t(key)),key);
  assert.match(output,/−∞ \/ −76.0 dB/);
  assert.match(output,/&lt;b&gt;Guest phone/);
  assert.doesNotMatch(output,/<b>Guest phone|a:42:3|m:player|[a-f]{64}/);
  assert.equal(listenerRoutes(mix,'bus.A4').rows[0].reason,'unassigned');
  assert.equal(listenerRoutes(studioMix(5,4,true),'bus.A3').trial,false);
});

test('never label an unverifiable listener or malformed matrix as isolated',()=>{
  assert.equal(listenerRoutes(interviewMix(),'not-a-bus'),null);
  for (const mutate of [
    m=>{m.edges.reverse();},m=>{m.shared=['in1','in2'];},m=>{m.edges[1].gain=13;},
    m=>{m.inputs[1].target='probe0';},m=>{m.inputs[1].pan=NaN;},m=>{m.inputs[0].mute='false';},
    m=>{m.racks={'in4:A2':{...emptyGraph(),feed:{scope:'in2:A2',from:'src'}}};}
  ]) {
    const mix=interviewMix();
    mutate(mix);
    assert.equal(listenerRoutes(mix,'bus.A3'),null);
    assert.ok(listenerTable({mix,t},{},'bus.A3').includes(t('listenerInvalid')));
  }
});

test('both route views reject stale compiled gates and reordered output columns',()=>{
  const mix=interviewMix();
  mix.racks={'in1:A3':{...emptyGraph(),links:[]}};
  assert.equal(listenerRoutes(mix,'bus.A3'),null);
  const swapped=studioMix(1,2,true);
  swapped.buses.reverse();
  swapped.edges.reverse();
  assert.equal(listenerRoutes(swapped,'bus.A1'),null);
});

test('listener inspection reads only route fields, even on other outputs',()=>{
  const mix=studioMix(1,2,true);
  Object.defineProperty(mix.edges[0],'privateLabel',{enumerable:true,get(){throw Error('unrelated read');}});
  assert.equal(listenerRoutes(mix,'bus.A2').rows[0].reason,'open');
});
