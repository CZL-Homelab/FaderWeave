// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic large-canvas scenes for the render-budget checks. The layout
// mirrors docs/canvas-verification.md: N stream racks of four processors and
// twelve notes each, plus two small bus racks. Pure synthetic data; no
// devices, no engine and no audio session are involved.
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { emptyGraph } from '../packages/routes/workflow.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { canvasBoard } from '../apps/studio/canvas-board.mjs';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
import { appearance } from '../apps/studio/canvas-wires.mjs';
import { widgetHeight } from '../apps/studio/canvas-widget.mjs';
import { defaultWidth } from '../apps/studio/canvas-sizing.mjs';

const kinds = ['highpass', 'eq', 'delay', 'gain'];
const noteColors = ['amber', 'mint', 'rose', 'blue'];
const PER_RACK = kinds.length + 12;

function rack(processors, notes, tag) {
  let graph = emptyGraph();
  for (const kind of processors) graph = editCanvas(graph, 'add', [], { kind });
  for (let i = 0; i < notes; i++) {
    graph = editCanvas(graph, 'add', [], { kind: 'note', x: 120 + (i % 4) * 140, y: 120 + Math.floor(i / 4) * 90 });
    const note = graph.nodes.at(-1);
    note.text = `${tag} · note ${i + 1}`;
    note.color = noteColors[i % noteColors.length];
  }
  return graph;
}

// Mount the real canvasFrames on a built scene with synthetic channel
// handles, so pointer drags run the production drag path in the shim.
export function attachFrames(scene, { channels = 4 } = {}) {
  const { dom, board, viewport, view, visual, layout, state } = scene;
  const handles = [];
  for (let i = 0; i < channels; i++) {
    const id = i < 2 ? `in${i + 1}` : `bus.${String.fromCharCode(65 + Math.floor(i / 2))}${(i % 2) + 1}`;
    const el = dom.doc.createElement('div');
    el.className = 'node';
    el.dataset.node = id;
    el.style.left = '20px';
    el.style.top = (60 + i * 130) + 'px';
    el.style.width = '180px';
    el.style.height = '64px';
    board.append(el);
    handles.push({ id: '@' + id, el, width: 180, height: 64, boundingRect: [20, 60 + i * 130, 180, 64] });
  }
  const actions = [];
  const frames = canvasFrames({
    viewport, board, zh: false, layout,
    recordLayout: () => {}, grow: () => {}, change: ids => view.redraw(ids),
    menu: () => {}, focus: () => {}, editable: () => true,
    action: (op, keys, args) => actions.push([op, keys, args]),
    selectionChanged: () => {}, zoom: () => {}, navigation: { mode: 'drag', guides: true },
    onTemplate: () => {}, dialog: { close() {} }, channelHandles: () => handles,
    channelPositions: new Map(), visual, reroutes: view.wires.reroutes
  });
  frames.refresh();
  return { frames, handles, actions, state };
}

// Build a mounted board with `racks` stream racks (four processors and twelve
// notes each) and two bus racks. Returns the real canvasBoard view plus the
// handles the checks need to drive it.
export function buildScene(dom, { racks: sendRacks = 16, busNotes = 2 } = {}) {
  const mix = studioMix(8, 8);
  const busScopes = mix.buses.slice(0, 2).map(bus => bus.id);
  const sends = mix.edges
    .filter(item => busScopes.includes(item.destinationNode))
    .slice(0, sendRacks)
    .map(item => item.id);
  const racks = new Map();
  sends.forEach((scope, index) => racks.set(scope, rack(kinds, 12, scope + index)));
  for (const scope of busScopes) racks.set(scope, rack([], busNotes, scope));
  const edge = scope => mix.edges.find(item => item.id === scope);
  const session = {
    nodes: [
      ...mix.inputs.map(item => ({ ...item, kind: 'input' })),
      ...mix.buses.slice(0, 2).map(item => ({ ...item, kind: 'bus' }))
    ]
  };
  const board = dom.doc.createElement('div');
  board.className = 'board';
  const nodes = dom.doc.createElement('div');
  nodes.className = 'nodes';
  board.append(nodes);
  const viewport = dom.doc.createElement('div');
  viewport.className = 'viewport';
  viewport.style.width = '1100px';
  viewport.style.height = '700px';
  viewport._rect = { left: 0, top: 0, width: 1100, height: 700 };
  viewport.append(board);
  dom.body.style.width = '1200px';
  dom.body.style.height = '800px';
  dom.body.append(viewport);
  const width = 2400, height = 1600;
  board.style.width = width + 'px';
  board.style.height = height + 'px';
  board._rect = { left: 0, top: 0, width, height };
  const state = { flags: new Map(), bends: new Map(), edge: null };
  const visual = appearance(state, racks);
  const layout = canvasLayout('');
  const commands = [];
  const view = canvasBoard({
    board, racks, edge, zh: false, command: (op, keys, args) => commands.push([op, keys, args]),
    title: scope => scope, state, inspect: () => {}, session, canPanel: false,
    visual, layout, beginBend: () => () => {}
  });
  // Give every card the size the live refresh() would assign so anchors and
  // the minimap have real geometry in the shim.
  for (const [key, el] of view.cards) {
    el.style.width = defaultWidth + 'px';
    const node = racks.get(key.split('/')[0])?.nodes.find(item => item.id === key.split('/')[1]);
    el.style.height = (node ? widgetHeight(node, false) : 120) + 'px';
  }
  // canvas-board reads view.locations[id] with bracket access: a plain object.
  const locations = Object.create(null);
  session.nodes.forEach((item, index) => {
    locations[item.id] = { x: 40, y: 60 + (index % 8) * 130, w: 180, h: 64 };
  });
  busScopes.forEach((scope, index) => {
    locations[scope] = { x: width - 260, y: 80 + index * 200, w: 180, h: 64 };
  });
  const paths = sends.map(scope => {
    const item = edge(scope);
    return { id: item.id, sourceNode: item.sourceNode, destinationNode: item.destinationNode, enabled: true, open: true };
  });
  const place = () => view.place(paths, locations, width, height, width, height);
  const cardCount = [...view.cards.values()].filter(el => el.dataset.kind !== undefined).length;
  return { dom, board, viewport, view, racks, sends, busScopes, mix, session, state, visual, layout,
    commands, locations, paths, width, height, place, edge, cardCount };
}
