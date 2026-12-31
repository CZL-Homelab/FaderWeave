// SPDX-License-Identifier: AGPL-3.0-only
// Production-legal synthetic scenes for the browser render-budget benchmark.
// 浏览器渲染预算基准的合法合成场景：8×8 合成混音，发送机架 4/8/16 个。
//
// The legacy Node shim scene (tests/canvas-budget-scene.mjs) intentionally
// renders an oversized board: 16 send racks plus two bus racks (18 racks) and
// one delay per rack (16 delay-family processors). Both shapes exceed the
// production caps and must never be copied into a scene the production
// validators see. This builder stays inside every cap rackPlan, saveScene and
// loadScene enforce:
//   - at most 16 racks, 64 processors and 64 compiled ops in one scene;
//   - at most 8 delay-family processors (delay, dualEcho, shortIR, reverb,
//     chorus, flanger); the fixture carries at most 2, so no rack needs to
//     drop its fourth processor;
//   - per rack: 18 nodes of at most 31, 5 links of at most 34, 4 processors
//     of at most 16 and 12 notes of at most 12.
// The 4/8/16 send-rack sizes give 64/128/256 cards and 20/40/80 wires.
// Pure data and pure modules only: no DOM, no devices, no audio, no browser.
import assert from 'node:assert/strict';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { emptyGraph, rackPlan } from '../packages/routes/workflow.mjs';
import { assignRacks } from '../packages/routes/workflow.mjs';
import { loadScene, readScenes, saveScene, studioMix } from '../packages/routes/studio.mjs';
import { widgetHeight } from '../apps/studio/canvas-widget.mjs';

export const DELAY_FAMILY = ['delay', 'dualEcho', 'shortIR', 'reverb', 'chorus', 'flanger'];
export const NOTE_COLORS = ['amber', 'mint', 'rose', 'blue'];
export const NOTES_PER_RACK = 12;
export const BOARD_WIDTH = 2400;
const noteHeight = widgetHeight({ kind: 'note' });

// The first three kinds carry no delay; the fourth is a delay only on every
// eighth rack, which keeps the scene far below the 8-processor delay cap
// while still exercising the counted path.
export const kindsFor = index =>
  ['highpass', 'eq', 'gain', index % 8 === 0 ? 'delay' : 'compressor'];

function rack(kinds, notes, tag) {
  let graph = emptyGraph();
  for (const kind of kinds) graph = editCanvas(graph, 'add', [], { kind });
  for (let i = 0; i < notes; i++) {
    graph = editCanvas(graph, 'add', [], {
      kind: 'note', x: 120 + (i % 4) * 140, y: 120 + Math.floor(i / 4) * 90
    });
    const note = graph.nodes.at(-1);
    note.text = `${tag} · note ${i + 1}`;
    note.color = NOTE_COLORS[i % NOTE_COLORS.length];
  }
  return graph;
}

// Board size mirrors the column stack canvasBoard.rows() computes: every
// unlinked note stacks in the first column, so one lane is as tall as its
// first processor plus twelve notes. Channels the lanes do not align also
// add rows below the last lane, exactly as canvasBoard's align() does.
function boardHeight(sendRacks) {
  let top = 62;
  for (let index = 0; index < sendRacks; index++) {
    const column0 = widgetHeight({ kind: kindsFor(index)[0] }) + 32 +
      NOTES_PER_RACK * (noteHeight + 32);
    top += Math.max(108, column0) + 42;
  }
  const sends = sendScopes(sendRacks);
  const aligned = new Set();
  for (const id of sends) {
    const edge = scopeEdge(id);
    aligned.add(edge.sourceNode);
    aligned.add(edge.destinationNode);
  }
  let bottom = top;
  for (const side of [true, false]) {
    let y = top + 36;
    for (const item of scopeSession().filter(node => (node.kind === 'input') === side)) {
      if (aligned.has(item.id)) continue;
      y += 122;
      bottom = Math.max(bottom, y - 50);
    }
  }
  return Math.max(420, bottom + 10) + 600;
}

function scopeSession() {
  const mix = studioMix(8, 8);
  return [
    ...mix.inputs.map(item => ({ id: item.id, kind: 'input' })),
    ...mix.buses.map(item => ({ id: item.id, kind: 'bus' }))
  ];
}
const scopeMix = () => studioMix(8, 8);
function scopeEdge(id) {
  return scopeMix().edges.find(item => item.id === id);
}
function sendScopes(sendRacks) {
  const mix = scopeMix();
  const busScopes = mix.buses.slice(0, 2).map(bus => bus.id);
  return mix.edges
    .filter(item => busScopes.includes(item.destinationNode))
    .slice(0, sendRacks)
    .map(item => item.id);
}

// Build one legal scene: `sendRacks` send racks of four linked processors
// plus twelve notes, on the full 8x8 synthetic topology. Sends run to the
// first two bus groups, matching the legacy fixture's selection rule.
export function budgetScene(sendRacks) {
  assert.ok(Number.isInteger(sendRacks) && sendRacks > 0 && sendRacks <= 16);
  const mix = scopeMix();
  const sends = sendScopes(sendRacks);
  assert.equal(sends.length, sendRacks);
  for (const id of sends) mix.edges.find(item => item.id === id).enabled = true;
  const racks = new Map();
  sends.forEach((scope, index) => racks.set(scope, rack(kindsFor(index), NOTES_PER_RACK, scope + index)));
  const session = scopeSession();
  const locations = {};
  session.forEach((item, index) => {
    locations[item.id] = {
      x: item.kind === 'input' ? 40 : BOARD_WIDTH - 260,
      y: (item.kind === 'input' ? 60 : 80) + (index % 8) * 130,
      w: 230, h: 98
    };
  });
  const paths = sends.map(scope => {
    const item = mix.edges.find(edge => edge.id === scope);
    return { id: item.id, sourceNode: item.sourceNode, destinationNode: item.destinationNode,
      enabled: true, open: true };
  });
  const width = BOARD_WIDTH;
  const height = boardHeight(sendRacks);
  return { mix, racks, sends, session, locations, paths, width, height };
}

// Strict, deterministic validation through the production entry points the
// real app uses: rackPlan caps, assignRacks, a saveScene/loadScene round trip
// and the readScenes storage bound. Returns the counted caps for reporting.
export function validateBudgetScene(scene) {
  const { mix, racks, sends } = scene;
  const graphs = Object.fromEntries(racks);
  assert.ok(Object.keys(graphs).length <= 16, 'rack cap');
  const plans = rackPlan({ ...mix, racks: graphs });
  assert.equal(plans.length, sends.length, 'every rack compiles to a plan');
  const nodes = [...racks.values()].flatMap(graph => graph.nodes);
  const processors = nodes.filter(node =>
    node.kind !== 'note' && node.kind !== 'source' && node.kind !== 'output' && node.kind !== 'recorder').length;
  assert.equal(processors, sends.length * 4);
  assert.ok(processors <= 64, 'processor cap');
  const delays = nodes.filter(node => DELAY_FAMILY.includes(node.kind)).length;
  assert.ok(delays <= 8, 'delay-family cap');
  assert.ok(plans.reduce((total, row) => total + row[2].length, 0) <= 64, 'compiled op cap');
  assert.ok(scene.height > 0 && scene.width >= 740);
  const staged = structuredClone(mix);
  assignRacks(staged, structuredClone(graphs));
  assert.ok(staged.racks && Object.keys(staged.racks).length === sends.length);
  const title = `Budget bench ${sends.length}`;
  const saved = saveScene(staged, title);
  assert.equal(saved.v, 1);
  assert.deepEqual(saved.racks, structuredClone(graphs));
  const loaded = loadScene(JSON.parse(JSON.stringify(saved)));
  assert.deepEqual(loaded.racks, structuredClone(graphs));
  const restored = readScenes(JSON.stringify([saved]));
  assert.equal(restored.length, 1, 'readScenes must keep a legal scene');
  assert.equal(restored[0].title, title);
  assert.deepEqual(restored[0].racks, structuredClone(graphs));
  return { plans, processors, delays };
}
