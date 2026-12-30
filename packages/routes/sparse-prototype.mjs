// SPDX-License-Identifier: AGPL-3.0-only
// P2 capacity research prototype: stable channel identities and sparse route
// edges kept apart from the live fixed 8x8 matrix in studio.mjs. Pure and
// synthetic only: no devices, no audio samples, no timers, no network, no
// persistence. Production code must never import this module. Scope, budgets,
// measured evidence and known gaps live in docs/sparse-routing-prototype.md.

// Every budget is explicit. edges = outputs x fanIn, so the configured edge
// count stays strictly below the dense inputs x outputs cell count at every
// tier (half at 16, a quarter at 32, an eighth at 64, a sixteenth at 128).
export const tiers = Object.freeze({
  16: Object.freeze({ inputs: 16, outputs: 16, edges: 128, fanIn: 8, history: 4 }),
  32: Object.freeze({ inputs: 32, outputs: 32, edges: 256, fanIn: 8, history: 6 }),
  64: Object.freeze({ inputs: 64, outputs: 64, edges: 512, fanIn: 8, history: 8 }),
  128: Object.freeze({ inputs: 128, outputs: 128, edges: 1024, fanIn: 8, history: 10 })
});

export class RouteError extends Error {
  constructor(code, detail) {
    super('Sparse route rejected (' + code + '): ' + detail);
    this.code = code;
    this.detail = detail;
  }
}

export const edgeKey = (from, to) => from + '>' + to;

// The same text scrubbing the live layer applies to labels and sources.
const controls = /[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu;
const cleanText = (value, max) => String(value ?? '').replace(controls, '').trim().slice(0, max);
// The same send range the live layer validates before it touches a matrix.
const validGain = gain => Number.isFinite(gain) && gain >= -60 && gain <= 12;
const validId = id => typeof id === 'string' && /^c[1-9]\d*$/.test(id);
const byId = (a, b) => Number(a.slice(1)) - Number(b.slice(1));
const freezeDeep = value => {
  if (value && typeof value === 'object') {
    for (const item of Object.values(value)) freezeDeep(item);
    Object.freeze(value);
  }
  return value;
};

// Validation helpers stay pure: they never touch the caller's state. Edge
// lookups are O(1) through the edge map and the incremental fan-in counts,
// so adding an edge never scans the edge list or the dense square.
function channelMap(state) {
  return new Map(state.channels.map(channel => [channel.id, channel]));
}
function requireChannel(state, id) {
  const channel = channelMap(state).get(id);
  if (!channel) throw new RouteError('unknownChannel', 'no channel with id ' + JSON.stringify(id));
  return channel;
}
function requireEdge(state, key) {
  const edge = state.edges[key];
  if (!edge) throw new RouteError('unknownEdge', 'no edge with key ' + JSON.stringify(key));
  return edge;
}
function copyState(state) {
  return { ...state,
    channels: state.channels.map(channel => ({ ...channel })),
    display: [...state.display],
    edges: { ...state.edges },
    fanIn: { ...state.fanIn },
    retired: [...state.retired],
    metrics: { ...state.metrics } };
}

// Ids come from a monotonic serial and are never reused, so display order,
// labels and bindings are orthogonal to identity. A router starts stopped,
// mirroring the live rule that Studio opens with no running mix.
export function createRouter(tier = 16) {
  if (!Object.hasOwn(tiers, tier)) throw new RouteError('tier', 'unknown capacity tier ' + JSON.stringify(tier));
  return {
    tier, budget: tiers[tier],
    serial: 1, stopped: true,
    channels: [], display: [], edges: {}, fanIn: {}, retired: [],
    edgeCount: 0, rev: 0,
    metrics: { edgeScans: 0, channelScans: 0 }
  };
}

export function addChannel(state, kind, label = '') {
  if (kind !== 'input' && kind !== 'output') throw new RouteError('kind', 'expected input or output');
  const budget = kind === 'input' ? state.budget.inputs : state.budget.outputs;
  const held = state.channels.filter(channel => channel.kind === kind).length;
  if (held >= budget) {
    throw new RouteError('budget' + (kind === 'input' ? 'Inputs' : 'Outputs'),
      'tier ' + state.tier + ' allows ' + budget + ' ' + kind + ' channels');
  }
  const next = copyState(state);
  next.metrics.channelScans += state.channels.length;
  const id = 'c' + next.serial++;
  next.channels.push({ id, kind, label: cleanText(label, 40), binding: '', muted: false });
  next.display.push(id);
  next.rev++;
  return next;
}

// Removing a channel retires its id and every incident edge in one pass.
export function removeChannel(state, id) {
  requireChannel(state, id);
  const next = copyState(state);
  next.metrics.edgeScans += Object.keys(state.edges).length;
  const kept = {};
  for (const [key, edge] of Object.entries(state.edges)) {
    if (edge.from === id || edge.to === id) next.fanIn[edge.to]--;
    else kept[key] = { ...edge };
  }
  next.edges = kept;
  next.edgeCount = Object.keys(kept).length;
  next.channels = next.channels.filter(channel => channel.id !== id);
  next.display = next.display.filter(item => item !== id);
  next.retired.push(id);
  next.rev++;
  return next;
}

export function renameChannel(state, id, label) {
  requireChannel(state, id);
  const next = copyState(state);
  next.metrics.channelScans += state.channels.length;
  next.channels.find(channel => channel.id === id).label = cleanText(label, 40);
  next.rev++;
  return next;
}

// Reassignment changes only the synthetic binding text and the display label.
// Identities, display order and configured edges survive it untouched.
export function reassignChannel(state, id, patch = {}) {
  requireChannel(state, id);
  if (Object.keys(patch).some(key => !['label', 'binding'].includes(key))) {
    throw new RouteError('patch', 'unknown reassignment field');
  }
  if (patch.binding !== undefined && (typeof patch.binding !== 'string' || patch.binding.length > 260)) {
    throw new RouteError('binding', 'binding must be a synthetic string of at most 260 characters');
  }
  const next = copyState(state);
  next.metrics.channelScans += state.channels.length;
  const target = next.channels.find(channel => channel.id === id);
  if (patch.label !== undefined) target.label = cleanText(patch.label, 40);
  if (patch.binding !== undefined) target.binding = cleanText(patch.binding, 260);
  next.rev++;
  return next;
}

export function reorderChannels(state, order) {
  if (!Array.isArray(order) || order.length !== state.channels.length) {
    throw new RouteError('order', 'display order must list every channel exactly once');
  }
  const known = new Set(state.channels.map(channel => channel.id));
  if (new Set(order).size !== order.length || order.some(id => !known.has(id))) {
    throw new RouteError('order', 'display order must list every channel exactly once');
  }
  const next = copyState(state);
  next.metrics.channelScans += state.channels.length;
  next.display = [...order];
  next.rev++;
  return next;
}

// One input reaches one output over one configured edge. Duplicate, dangling,
// reversed and over-budget requests are rejected before anything is copied,
// so the caller's state is byte-for-byte intact after every failure.
export function connect(state, from, to, gain = 0) {
  const index = channelMap(state);
  const source = index.get(from), target = index.get(to);
  if (!source || !target) {
    throw new RouteError('unknownChannel',
      'dangling edge endpoint ' + JSON.stringify(from ?? '') + ' -> ' + JSON.stringify(to ?? ''));
  }
  if (source.kind !== 'input' || target.kind !== 'output') {
    throw new RouteError('direction', 'edges run from an input channel to an output channel');
  }
  const key = edgeKey(from, to);
  if (state.edges[key]) throw new RouteError('duplicateEdge', 'edge ' + key + ' is already configured');
  if (!validGain(gain)) throw new RouteError('gain', 'send gain must be a finite value between -60 and 12 dB');
  if (state.edgeCount >= state.budget.edges) {
    throw new RouteError('budgetEdges', 'tier ' + state.tier + ' allows ' + state.budget.edges + ' configured edges');
  }
  if ((state.fanIn[to] ?? 0) >= state.budget.fanIn) {
    throw new RouteError('budgetEdges', 'output ' + to + ' already carries ' + state.budget.fanIn + ' sends');
  }
  const next = copyState(state);
  next.metrics.channelScans += state.channels.length;
  // The duplicate check examined exactly this one key slot, never the list.
  next.metrics.edgeScans += 1;
  next.edges[key] = { key, from, to, gain, enabled: true };
  next.fanIn[to] = (next.fanIn[to] ?? 0) + 1;
  next.edgeCount++;
  next.rev++;
  return next;
}

export function disconnect(state, key) {
  requireEdge(state, key);
  const next = copyState(state);
  next.metrics.edgeScans += 1;
  const edge = next.edges[key];
  delete next.edges[key];
  next.fanIn[edge.to]--;
  next.edgeCount--;
  next.rev++;
  return next;
}

export function setEdge(state, key, patch = {}) {
  requireEdge(state, key);
  if (Object.keys(patch).some(k => !['gain', 'enabled'].includes(k))) throw new RouteError('patch', 'unknown edge field');
  if (patch.gain !== undefined && !validGain(patch.gain)) {
    throw new RouteError('gain', 'send gain must be a finite value between -60 and 12 dB');
  }
  if (patch.enabled !== undefined && typeof patch.enabled !== 'boolean') throw new RouteError('patch', 'enabled must be a boolean');
  const next = copyState(state);
  next.metrics.edgeScans += 1;
  const edge = next.edges[key];
  if (patch.gain !== undefined) edge.gain = patch.gain;
  if (patch.enabled !== undefined) edge.enabled = patch.enabled;
  next.rev++;
  return next;
}

export function setMuted(state, id, muted) {
  requireChannel(state, id);
  if (typeof muted !== 'boolean') throw new RouteError('muted', 'muted must be a boolean');
  const next = copyState(state);
  next.metrics.channelScans += state.channels.length;
  next.channels.find(channel => channel.id === id).muted = muted;
  next.rev++;
  return next;
}

// Stop and start are explicit mutations. A stop closes every gate without
// touching the configured edges; a start restores exactly the previous gates.
export function stop(state) {
  if (state.stopped) return state;
  const next = copyState(state);
  next.stopped = true;
  next.rev++;
  return next;
}
export function start(state) {
  if (!state.stopped) return state;
  const next = copyState(state);
  next.stopped = false;
  next.rev++;
  return next;
}

// Synthetic gates only. The reason vocabulary follows packages/routes/mix.mjs
// so the two layers stay comparable, but a level here is a configured send
// multiplier, never a measurement and never proof of sound at a destination.
const reasons = ['stopped', 'disconnected', 'muted', 'sendOff', 'busMuted', 'open'];
function edgeReason(state, edge, index) {
  if (state.stopped) return 'stopped';
  if (!edge.enabled) return 'disconnected';
  if (index.get(edge.from).muted) return 'muted';
  if (edge.gain <= -60) return 'sendOff';
  if (index.get(edge.to).muted) return 'busMuted';
  return 'open';
}
export function levels(state) {
  const index = channelMap(state);
  return Object.keys(state.edges).sort().map(key => {
    const edge = state.edges[key];
    const reason = edgeReason(state, edge, index);
    return { key, from: edge.from, to: edge.to, reason, open: reason === 'open',
      level: reason === 'open' ? 10 ** (edge.gain / 20) : 0 };
  });
}

// Configured and open counts stay separate: a configured route is not a
// verified delivery, the same distinction the live layer keeps.
export function summarize(state) {
  const index = channelMap(state);
  const byReason = Object.fromEntries(reasons.map(reason => [reason, 0]));
  for (const edge of Object.values(state.edges)) byReason[edgeReason(state, edge, index)]++;
  const inputs = state.channels.filter(channel => channel.kind === 'input').length;
  return {
    tier: state.tier, stopped: state.stopped,
    channels: state.channels.length, inputs, outputs: state.channels.length - inputs,
    edges: state.edgeCount, open: byReason.open, byReason, rev: state.rev,
    scans: { channelScans: state.channels.length, edgeScans: state.edgeCount }
  };
}

// A snapshot is the canonical whole state: channels sorted by id, edges
// sorted by key, deep frozen. The same operation sequence always produces
// the same serialized bytes, on any run.
export function snapshot(state) {
  return freezeDeep({
    tier: state.tier, budget: state.budget,
    serial: state.serial, stopped: state.stopped,
    channels: state.channels.map(channel => ({ ...channel })).sort((a, b) => byId(a.id, b.id)),
    display: [...state.display],
    edges: Object.keys(state.edges).sort().map(key => ({ ...state.edges[key] })),
    fanIn: { ...state.fanIn },
    retired: [...state.retired],
    edgeCount: state.edgeCount, rev: state.rev,
    metrics: { ...state.metrics }
  });
}

// Restore rebuilds a state only from a fully validated record. One bad field
// rejects the whole record; nothing partial is ever applied.
export function restore(record) {
  const fail = detail => { throw new RouteError('snapshot', detail); };
  if (!record || typeof record !== 'object' || Array.isArray(record)) fail('record must be an object');
  if (!Object.hasOwn(tiers, record.tier)) fail('unknown tier');
  const budget = tiers[record.tier];
  if (JSON.stringify(record.budget) !== JSON.stringify(budget)) fail('budget does not match the tier table');
  for (const field of ['serial', 'edgeCount', 'rev']) {
    if (!Number.isInteger(record[field]) || record[field] < 0) fail(field + ' must be a non-negative integer');
  }
  if (typeof record.stopped !== 'boolean') fail('stopped must be a boolean');
  if (!Array.isArray(record.channels) || !Array.isArray(record.display) || !Array.isArray(record.edges) ||
      !Array.isArray(record.retired) || !record.fanIn || typeof record.fanIn !== 'object' || Array.isArray(record.fanIn)) {
    fail('record lists are malformed');
  }
  if (!record.metrics || !Number.isInteger(record.metrics.edgeScans) || record.metrics.edgeScans < 0 ||
      !Number.isInteger(record.metrics.channelScans) || record.metrics.channelScans < 0) fail('metrics are malformed');
  if (record.channels.length !== new Set(record.channels.map(channel => channel && channel.id)).size) {
    fail('duplicate channel id');
  }
  for (const channel of record.channels) {
    if (!channel || !validId(channel.id) || Number(channel.id.slice(1)) >= record.serial) fail('channel id outside the serial');
    if (channel.kind !== 'input' && channel.kind !== 'output') fail('unknown channel kind');
    if (typeof channel.label !== 'string' || channel.label !== cleanText(channel.label, 40)) fail('channel label is not clean');
    if (typeof channel.binding !== 'string' || channel.binding.length > 260) fail('channel binding is malformed');
    if (typeof channel.muted !== 'boolean') fail('channel muted must be a boolean');
  }
  const ids = new Set(record.channels.map(channel => channel.id));
  if (new Set(record.retired).size !== record.retired.length ||
      record.retired.some(id => !validId(id) || ids.has(id) || Number(id.slice(1)) >= record.serial)) {
    fail('retired ids are malformed or reused');
  }
  if (record.display.length !== ids.size || new Set(record.display).size !== ids.size ||
      record.display.some(id => !ids.has(id))) {
    fail('display order is not a permutation of the channel ids');
  }
  const inputs = record.channels.filter(channel => channel.kind === 'input').length;
  const outputs = record.channels.length - inputs;
  if (inputs > budget.inputs || outputs > budget.outputs) fail('channel count exceeds the tier budget');
  if (record.edgeCount !== record.edges.length) fail('edgeCount disagrees with the edge list');
  if (record.edgeCount > budget.edges) fail('edge count exceeds the tier budget');
  const index = new Map(record.channels.map(channel => [channel.id, channel]));
  const fanIn = {};
  const keys = new Set();
  for (const edge of record.edges) {
    if (!edge || typeof edge.key !== 'string' || keys.has(edge.key)) fail('duplicate or malformed edge key');
    keys.add(edge.key);
    const source = index.get(edge.from), target = index.get(edge.to);
    if (!source || !target) fail('edge endpoint does not exist');
    if (source.kind !== 'input' || target.kind !== 'output') fail('edge direction is reversed');
    if (edge.key !== edgeKey(edge.from, edge.to)) fail('edge key disagrees with its endpoints');
    if (!validGain(edge.gain)) fail('edge gain is out of range');
    if (typeof edge.enabled !== 'boolean') fail('edge enabled must be a boolean');
    fanIn[edge.to] = (fanIn[edge.to] ?? 0) + 1;
    if (fanIn[edge.to] > budget.fanIn) fail('edge fan-in exceeds the tier budget');
  }
  for (const [id, count] of Object.entries(record.fanIn)) {
    if (!Number.isInteger(count) || count < 0 || count !== (fanIn[id] ?? 0) || !index.has(id)) {
      fail('fan-in count disagrees with the edge list');
    }
  }
  return {
    tier: record.tier, budget,
    serial: record.serial, stopped: record.stopped,
    channels: record.channels.map(channel => ({ ...channel })),
    display: [...record.display],
    edges: Object.fromEntries(record.edges.map(edge => [edge.key, { ...edge }])),
    fanIn: { ...record.fanIn },
    retired: [...record.retired],
    edgeCount: record.edgeCount, rev: record.rev,
    metrics: { ...record.metrics }
  };
}

// Bounded rollback stack. Depth is part of the tier budget, so a session can
// never grow history without bound, and an empty stack refuses to pop.
export function createRollback(state) {
  const limit = state.budget.history;
  const stack = [];
  return {
    limit,
    get depth() { return stack.length; },
    push(current = state) {
      if (stack.length >= limit) throw new RouteError('budgetHistory', 'rollback depth ' + limit + ' is already reached');
      stack.push(snapshot(current));
      return stack.length;
    },
    rollback() {
      if (!stack.length) throw new RouteError('emptyHistory', 'no snapshot to roll back to');
      return restore(stack.pop());
    }
  };
}
