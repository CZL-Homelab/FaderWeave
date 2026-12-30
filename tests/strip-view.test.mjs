// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { createNode, makePreset, withRecorder } from '../packages/routes/workflow.mjs';
import { translator } from '../apps/console/i18n.mjs';
import { stripChain, stripMessages } from '../apps/studio/strip-view.mjs';

const describe=(graph,lang='en')=>stripChain(graph,lang,translator(lang,stripMessages));

test('Mixer summaries follow the compiled route, independent of layout, notes and idle processors',()=>{
  const graph=withRecorder(makePreset('voice'));
  graph.nodes.push(createNode(graph,'note',0,0));
  graph.nodes.push(createNode(graph,'reverb',10,10));
  graph.nodes.reverse();
  const before=structuredClone(graph);
  assert.equal(describe(graph),'High pass → Low pass → Gain');
  assert.equal(describe(graph,'zh'),'低切 → 高切 → 增益');
  assert.deepEqual(graph,before);
  graph.nodes.find(n=>n.kind==='lowpass').bypass=true;
  assert.equal(describe(graph),'High pass → Gain');
  graph.nodes.find(n=>n.kind==='gain').values[0]=-60;
  assert.equal(describe(graph),'No signal path');
  graph.bypass=true;
  assert.equal(describe(graph),'Bypassed');
});

test('The compact summary only marks a parallel merge if both branches reach it',()=>{
  const graph=makePreset('room');
  assert.equal(describe(graph),'Parallel · High pass · Reverb · Mixer');
  graph.links=graph.links.filter(link=>link.port!==1);
  assert.equal(describe(graph),'Mixer');
  graph.nodes.find(n=>n.kind==='mix').bypass=true;
  assert.equal(describe(graph),'Direct');
});
