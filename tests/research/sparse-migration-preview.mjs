// SPDX-License-Identifier: AGPL-3.0-only
// P2 read-only migration preview. Research-only, same convention as
// sparse-router.mjs: production code must never import this module.
//
// This is a report surface only. It maps a Studio scene/mix (the shape
// produced by studioMix in packages/routes/studio.mjs, read by the caller)
// onto stable input/output IDs, route enabled/gain, per-channel mute and the
// global running/stop gate. It never writes to a device, touches audio,
// persistence, timers or network, and never mutates its input.
//
// sparse-router.mjs already proves that an 8x8 Studio plan agrees with the
// sparse router on every shared gate, and owns tier budgets, cN identities
// and live gate evaluation (levels). This module does not duplicate that
// proof. It adds the missing migration surface: a frozen, order-independent
// preview, warnings for fields outside route/mute/stop, structured
// (non-throwing) rejections, and a reverse lookup back to the source edge.
//
// Identity choice: stable IDs are keyed by the original sourceId, never by
// array position. A caller may supply an explicit `mapping` of
// sourceId -> stableId. When no mapping is supplied, IDs are derived
// deterministically from the sourceId itself: inputs `in<N>` stay `in<N>`
// and buses `bus.<CODE>` become `out<rank>` where rank is the canonical
// (natural-sorted) rank of the bus sourceId among buses. Shuffling
// mix.inputs / mix.buses therefore yields the same preview.
//
// `running` defaults to false: scenes are recalled stopped. It is only
// ever taken from the caller's explicit `running` (or `stopped`) option;
// this module never auto-starts a mix or binds devices.
//
// Route `reason` is the sparse-model gate only (stopped, disconnected,
// muted, sendOff, busMuted, open), computed solely from represented fields,
// mirroring sparse-router's edgeReason. Channel fader, pan, solo and
// assignment state are outside the preview and are reported as warnings,
// so `reason` is not a full mix.mjs trace() evaluation.
//
// Any rejection returns a frozen { ok: false, rejected: [{ code, detail }] }
// with a stable code and no partial preview. Successful previews carry
// `rejected: []`.

import { tiers } from './sparse-router.mjs';

export const PREVIEW_VERSION = 1;
export const migrationTiers = tiers;

const TIER_ORDER = [16, 32, 64, 128];
const GAIN_MIN = -60;
const GAIN_MAX = 12;
const SCENE_FIELDS = new Set(['inputs', 'buses', 'edges']);
// Fields actually carried into the preview. Everything else on a channel
// or edge is dropped and reported once per field + scope as a warning.
const CHANNEL_FIELDS = new Set(['id', 'kind', 'mute', 'alias', 'label', 'titleKey']);
const EDGE_FIELDS = new Set(['id', 'sourceNode', 'destinationNode', 'enabled', 'gain']);
const SCOPE_RANK = { scene: 0, input: 1, output: 2, edge: 3 };

const freezeDeep = value => {
  if (value && typeof value === 'object') {
    for (const item of Object.values(value)) freezeDeep(item);
    Object.freeze(value);
  }
  return value;
};

const isObject = value => Boolean(value) && typeof value === 'object' && !Array.isArray(value);

const reject = (code, detail) => freezeDeep({
  ok: false,
  rejected: [{ code, detail: String(detail) }]
});

// Natural ordering: embedded numbers compare numerically, so c10 follows
// c9 and bus.B2 follows bus.B10 without display order getting a vote.
function naturalCompare(a, b) {
  const left = String(a).split(/(\d+)/gu);
  const right = String(b).split(/(\d+)/gu);
  for (let i = 0; i < Math.max(left.length, right.length); i++) {
    const x = left[i] ?? '';
    const y = right[i] ?? '';
    if (x === y) continue;
    if (/^\d+$/u.test(x) && /^\d+$/u.test(y)) return Number(x) - Number(y);
    return x < y ? -1 : 1;
  }
  return 0;
}

const controls = /[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu;
const cleanTitle = value => typeof value === 'string'
  ? value.replace(controls, '').trim().slice(0, 40).trimEnd() : '';

function titleFor(channel) {
  for (const field of ['alias', 'label', 'titleKey', 'role']) {
    const title = cleanTitle(channel[field]);
    if (title) return title;
  }
  return String(channel.id);
}

// Canonical 1-based position of each sourceId among its kind, by
// natural-sorted sourceId. Independent of the order of the input arrays.
function canonicalPositions(list) {
  const sorted = [...list].sort((a, b) => naturalCompare(a.id, b.id));
  return new Map(sorted.map((channel, index) => [channel.id, index + 1]));
}

function meaningfulSceneValue(value) {
  if (value === undefined || value === null) return false;
  if (typeof value === 'boolean') return value;
  if (typeof value === 'string') return value.length > 0;
  if (Array.isArray(value)) return value.length > 0;
  if (typeof value === 'object') return Object.keys(value).length > 0;
  return true;
}

function collectWarnings(mix) {
  const found = new Map();
  const add = (scope, field) => {
    const key = scope + '\u0000' + field;
    if (!found.has(key)) found.set(key, { code: 'unrepresentableField', field, scope });
  };
  for (const field of Object.keys(mix)) {
    if (!SCENE_FIELDS.has(field) && meaningfulSceneValue(mix[field])) add('scene', field);
  }
  for (const channel of mix.inputs) {
    for (const field of Object.keys(channel)) if (!CHANNEL_FIELDS.has(field)) add('input', field);
  }
  for (const channel of mix.buses) {
    for (const field of Object.keys(channel)) if (!CHANNEL_FIELDS.has(field)) add('output', field);
  }
  for (const edge of mix.edges) {
    for (const field of Object.keys(edge)) if (!EDGE_FIELDS.has(field)) add('edge', field);
  }
  return [...found.values()].sort((a, b) =>
    SCOPE_RANK[a.scope] - SCOPE_RANK[b.scope] || naturalCompare(a.field, b.field));
}

function validateChannels(list, expectedKinds) {
  if (!Array.isArray(list) || list.length === 0) return null;
  const seen = new Set();
  for (const channel of list) {
    if (!isObject(channel) || typeof channel.id !== 'string' || !channel.id ||
        typeof channel.mute !== 'boolean' ||
        (channel.kind !== undefined && !expectedKinds.includes(channel.kind))) {
      return null;
    }
    if (seen.has(channel.id)) return { duplicate: channel.id };
    seen.add(channel.id);
  }
  return { list, seen };
}

// Endpoint may be a sourceId string (order-independent) or a 0-based
// integer index into the array as presented at call time. Integers are
// display-order references; strings are the shuffle-safe form.
function resolveEndpoint(value, kind, list, idSet) {
  if (Number.isInteger(value)) {
    if (value < 0 || value >= list.length) {
      return reject('edgeIndexOutOfRange',
        kind + ' edge index ' + value + ' is outside 0..' + (list.length - 1));
    }
    return { sourceId: list[value].id };
  }
  if (typeof value !== 'string' || !value) {
    return reject('invalidEdge', kind + ' edge endpoint must be a sourceId or an index');
  }
  if (kind === 'input') {
    const match = /^in(\d+)$/u.exec(value);
    if (match && (Number(match[1]) < 1 || Number(match[1]) > list.length)) {
      return reject('edgeIndexOutOfRange', 'input edge index ' + match[1] + ' is outside 1..' + list.length);
    }
  } else {
    const match = /^bus\.[A-Za-z]+(\d+)$/u.exec(value);
    if (match && Number(match[1]) < 1) {
      return reject('edgeIndexOutOfRange', 'output edge index ' + match[1] + ' is outside 1..');
    }
  }
  if (!idSet.has(value)) {
    return reject('unknownChannel', 'edge references unknown ' + kind + ' ' + JSON.stringify(value));
  }
  return { sourceId: value };
}

function deriveMapping(inputs, buses, inputPositions, outputPositions) {
  const mapping = new Map();
  for (const channel of inputs) {
    const match = /^in(\d+)$/u.exec(channel.id);
    mapping.set(channel.id, match ? 'in' + Number(match[1]) : channel.id);
  }
  for (const channel of buses) {
    if (/^bus\.[A-Za-z]+\d+$/u.test(channel.id)) {
      mapping.set(channel.id, 'out' + outputPositions.get(channel.id));
    } else {
      mapping.set(channel.id, channel.id);
    }
  }
  return mapping;
}

function resolveMapping(mappingOption, inputs, buses, allIds) {
  if (mappingOption === undefined) return deriveMapping(inputs, buses,
    canonicalPositions(inputs), canonicalPositions(buses));
  let entries;
  if (mappingOption instanceof Map) entries = [...mappingOption.entries()];
  else if (isObject(mappingOption)) entries = Object.entries(mappingOption);
  else return reject('invalidMapping', 'mapping must be an object or a Map of sourceId -> stableId');
  entries.sort((a, b) => naturalCompare(String(a[0]), String(b[0])));
  const resolved = new Map();
  const stableOwners = new Map();
  for (const [sourceId, stableId] of entries) {
    if (typeof sourceId !== 'string' || !sourceId || typeof stableId !== 'string' || !stableId) {
      return reject('invalidMapping', 'mapping keys and stable IDs must be non-empty strings');
    }
    if (stableOwners.has(stableId)) {
      return reject('duplicateStableId',
        'stable ID ' + JSON.stringify(stableId) + ' is assigned to both ' +
        JSON.stringify(stableOwners.get(stableId)) + ' and ' + JSON.stringify(sourceId));
    }
    if (!allIds.has(sourceId)) {
      return reject('unknownChannel', 'mapping names unknown channel ' + JSON.stringify(sourceId));
    }
    stableOwners.set(stableId, sourceId);
    resolved.set(sourceId, stableId);
  }
  for (const channel of [...inputs, ...buses]) {
    if (!resolved.has(channel.id)) {
      return reject('missingMapping', 'mapping has no stable ID for ' + JSON.stringify(channel.id));
    }
  }
  return resolved;
}

export function previewMigration(mix, options = {}) {
  if (options === null || options === undefined) options = {};
  if (!isObject(options)) return reject('invalidOptions', 'options must be an object');

  let running = false;
  if (options.running !== undefined || options.stopped !== undefined) {
    if (options.running !== undefined && typeof options.running !== 'boolean') {
      return reject('invalidRunning', 'running must be a boolean');
    }
    if (options.stopped !== undefined && typeof options.stopped !== 'boolean') {
      return reject('invalidRunning', 'stopped must be a boolean');
    }
    if (options.running !== undefined && options.stopped !== undefined &&
        options.running === options.stopped) {
      return reject('invalidRunning', 'running and stopped disagree');
    }
    running = options.running !== undefined ? options.running : !options.stopped;
  }
  if (options.tier !== undefined &&
      (!Number.isInteger(options.tier) || !Object.hasOwn(tiers, options.tier))) {
    return reject('invalidTier', 'unknown capacity tier ' + JSON.stringify(options.tier));
  }

  if (!isObject(mix) || !Array.isArray(mix.inputs) || !Array.isArray(mix.buses) ||
      !Array.isArray(mix.edges)) {
    return reject('invalidScene', 'scene must have inputs, buses and edges arrays');
  }
  const inputCheck = validateChannels(mix.inputs, ['input']);
  if (!inputCheck) return reject('invalidScene', 'inputs must be non-empty channels with string ids and boolean mutes');
  if (inputCheck.duplicate) {
    return reject('duplicateSourceId', 'duplicate source ID ' + JSON.stringify(inputCheck.duplicate));
  }
  const outputCheck = validateChannels(mix.buses, ['physicalOutput', 'output']);
  if (!outputCheck) return reject('invalidScene', 'buses must be non-empty channels with string ids and boolean mutes');
  if (outputCheck.duplicate) {
    return reject('duplicateSourceId', 'duplicate source ID ' + JSON.stringify(outputCheck.duplicate));
  }
  for (const id of outputCheck.seen) {
    if (inputCheck.seen.has(id)) {
      return reject('duplicateSourceId', 'duplicate source ID ' + JSON.stringify(id));
    }
  }

  let tier = options.tier;
  if (tier === undefined) {
    tier = TIER_ORDER.find(candidate =>
      mix.inputs.length <= tiers[candidate].inputs &&
      mix.buses.length <= tiers[candidate].outputs);
    if (tier === undefined) {
      return reject('tierCapacity',
        mix.inputs.length + ' inputs and ' + mix.buses.length + ' outputs exceed every tier');
    }
  } else if (mix.inputs.length > tiers[tier].inputs || mix.buses.length > tiers[tier].outputs) {
    return reject('tierCapacity',
      'tier ' + tier + ' allows ' + tiers[tier].inputs + ' inputs and ' +
      tiers[tier].outputs + ' outputs, scene has ' + mix.inputs.length + ' and ' + mix.buses.length);
  }
  const budget = tiers[tier];

  const allIds = new Set([...inputCheck.seen, ...outputCheck.seen]);
  const mapping = resolveMapping(options.mapping, mix.inputs, mix.buses, allIds);
  // resolveMapping returns a Map on success and a frozen rejection otherwise.
  if (!(mapping instanceof Map)) return mapping;
  const stableBySource = mapping;
  const seenStable = new Map();
  for (const [sourceId, stableId] of stableBySource) {
    if (seenStable.has(stableId)) {
      return reject('duplicateStableId',
        'stable ID ' + JSON.stringify(stableId) + ' is assigned to both ' +
        JSON.stringify(seenStable.get(stableId)) + ' and ' + JSON.stringify(sourceId));
    }
    seenStable.set(stableId, sourceId);
  }

  const routes = [];
  const seenPairs = new Set();
  const seenEdgeIds = new Set();
  for (const edge of mix.edges) {
    if (!isObject(edge)) return reject('invalidEdge', 'edge must be an object');
    const from = resolveEndpoint(edge.sourceNode, 'input', mix.inputs, inputCheck.seen);
    if (!from.sourceId) return from;
    const to = resolveEndpoint(edge.destinationNode, 'output', mix.buses, outputCheck.seen);
    if (!to.sourceId) return to;
    if (typeof edge.enabled !== 'boolean') {
      return reject('invalidEdge', 'edge ' + JSON.stringify(edge.id ?? from.sourceId) + ' enabled must be a boolean');
    }
    if (!Number.isFinite(edge.gain) || edge.gain < GAIN_MIN || edge.gain > GAIN_MAX) {
      return reject('gainOutOfRange',
        'edge gain must be a finite value between ' + GAIN_MIN + ' and ' + GAIN_MAX + ' dB');
    }
    const pair = from.sourceId + '\u0000' + to.sourceId;
    if (seenPairs.has(pair)) {
      return reject('duplicateEdge', 'duplicate edge ' + from.sourceId + ' -> ' + to.sourceId);
    }
    seenPairs.add(pair);
    const sourceEdgeId = typeof edge.id === 'string' && edge.id
      ? edge.id : from.sourceId + ':' + to.sourceId;
    if (seenEdgeIds.has(sourceEdgeId)) {
      return reject('duplicateEdge', 'duplicate edge id ' + JSON.stringify(sourceEdgeId));
    }
    seenEdgeIds.add(sourceEdgeId);
    routes.push({
      from: stableBySource.get(from.sourceId),
      to: stableBySource.get(to.sourceId),
      fromSourceId: from.sourceId,
      toSourceId: to.sourceId,
      sourceEdgeId,
      enabled: edge.enabled,
      gain: edge.gain
    });
  }
  if (routes.length > budget.edges) {
    return reject('tierCapacity', 'tier ' + tier + ' allows ' + budget.edges + ' edges');
  }
  const fanIn = new Map();
  for (const route of routes) {
    const count = (fanIn.get(route.toSourceId) ?? 0) + 1;
    if (count > budget.fanIn) {
      return reject('tierCapacity',
        'output ' + JSON.stringify(route.toSourceId) + ' exceeds tier ' + tier + ' fan-in ' + budget.fanIn);
    }
    fanIn.set(route.toSourceId, count);
  }

  const inputPositions = canonicalPositions(mix.inputs);
  const outputPositions = canonicalPositions(mix.buses);
  const buildChannel = (channel, position) => ({
    stableId: stableBySource.get(channel.id),
    sourceId: channel.id,
    title: titleFor(channel),
    position
  });
  const inputs = mix.inputs.map(channel => buildChannel(channel, inputPositions.get(channel.id)))
    .sort((a, b) => naturalCompare(a.stableId, b.stableId));
  const outputs = mix.buses.map(channel => buildChannel(channel, outputPositions.get(channel.id)))
    .sort((a, b) => naturalCompare(a.stableId, b.stableId));

  const muteBySource = new Map([...mix.inputs, ...mix.buses].map(channel => [channel.id, channel.mute]));
  const mutes = {};
  for (const channel of [...inputs, ...outputs].sort((a, b) => naturalCompare(a.stableId, b.stableId))) {
    mutes[channel.stableId] = muteBySource.get(channel.sourceId);
  }

  routes.sort((a, b) => naturalCompare(a.from, b.from) || naturalCompare(a.to, b.to) ||
    naturalCompare(a.sourceEdgeId, b.sourceEdgeId));
  for (const route of routes) {
    route.reason = !running ? 'stopped'
      : !route.enabled ? 'disconnected'
      : muteBySource.get(route.fromSourceId) ? 'muted'
      : route.gain <= GAIN_MIN ? 'sendOff'
      : muteBySource.get(route.toSourceId) ? 'busMuted'
      : 'open';
  }

  return freezeDeep({
    ok: true,
    version: PREVIEW_VERSION,
    tier,
    inputs,
    outputs,
    routes,
    mutes,
    running,
    stopped: !running,
    warnings: collectWarnings(mix),
    rejected: []
  });
}

// Pure reverse lookup: stable pair -> the original edge id carried by the
// preview (for studioMix scenes, `input.id + ':' + bus.code`). Returns null
// when the preview is not a successful preview or the pair is not routed.
// The lookup never inspects display order; it uses only stable IDs.
export function reverseRoute(preview, stableFrom, stableTo) {
  if (!preview || preview.ok !== true || !Array.isArray(preview.routes)) return null;
  const route = preview.routes.find(candidate =>
    candidate.from === stableFrom && candidate.to === stableTo);
  return route ? route.sourceEdgeId : null;
}
