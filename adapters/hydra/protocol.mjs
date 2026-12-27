// SPDX-License-Identifier: AGPL-3.0-only
// Wire contract pinned in third_party/upstreams.json. Keep only the fields we display.
import { channels, faderDb } from '../../packages/routes/mix.mjs';

function check(condition) {
  if (!condition) throw new Error('Incompatible Hydra data');
}
const record = value => value !== null && typeof value === 'object' && !Array.isArray(value);
const index = (value, max) => Number.isInteger(value) && value >= 0 && value < max;
function label(value) {
  check(typeof value === 'string' && value.length <= 4096);
  return value.replace(/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu, ' ').trim();
}

function decode(field, n) {
  check(Number.isFinite(n) && n >= 0 && n <= 1);
  if (field === 'gain') return faderDb(n);
  if (field === 'pan') return Math.round((n * 2 - 1) * 100);
  check(n === 0 || n === 1);
  return n === 1;
}

// Bind a fresh parameter directory *after* validating a whole snapshot. Deltas
// can include other clients' watched parameters, which have no entry here.
export function snapshot(message) {
  const { inputs, buses, params, scenes = [], scene = -1 } = message;
  check(message.t === 'state' && record(params));
  check(Array.isArray(inputs) && inputs.length <= 16 && Array.isArray(buses) && buses.length <= 16);
  check(Array.isArray(scenes) && scenes.length <= 64 && (scene === -1 || index(scene, scenes.length)));
  const bindings = new Map();
  const bind = (target, field, key) => {
    const param = params[key];
    check(record(param) && !bindings.has(key));
    target[field] = decode(field, param.n);
    bindings.set(key, { target, field });
  };
  const strips = inputs.map(item => {
    check(record(item) && index(item.i, 16) && item.id === 'in' + (item.i + 1));
    const input = { id: item.id, kind: 'input', name: label(item.name), src: label(item.src) };
    for (const key of ['gain', 'mute', 'solo', 'pan']) bind(input, key, input.id + '.' + key);
    return input;
  });
  const outputs = buses.map(item => {
    check(record(item) && index(item.i, 16));
    const hardware = item.i < 8;
    const ordinal = item.i % 8 + 1;
    check(item.hw === hardware && item.code === (hardware ? 'A' : 'B') + ordinal);
    check(item.label === (hardware ? 'H' : 'V') + ordinal);
    const bus = {
      id: 'bus.' + item.code, code: item.code, label: item.label, name: label(item.name),
      kind: hardware ? 'physicalOutput' : 'virtualCaptureSink'
    };
    for (const key of ['gain', 'mute']) bind(bus, key, bus.id + '.' + key);
    if (params[bus.id + '.sel']) bind(bus, 'listened', bus.id + '.sel');
    return bus;
  });
  const edges = strips.flatMap(input => outputs.map(bus => {
    const edge = { id: input.id + ':' + bus.code, sourceNode: input.id, destinationNode: bus.id };
    bind(edge, 'enabled', input.id + '.route.' + bus.code);
    bind(edge, 'gain', input.id + '.send.' + bus.code);
    return edge;
  }));
  const mix = {
    inputs: strips, buses: outputs, edges, scene: scene === -1 ? '' : label(scenes[scene]),
    version: label(message.version ?? '')
  };
  const order = channels(mix).map(channel => channel.id);
  if (params['mon.on']) bind(mix, 'monitor', 'mon.on');
  return { mix, order, bindings };
}

export function update(snapshot, delta) {
  check(record(delta));
  const changes = [];
  for (const [key, pair] of Object.entries(delta)) {
    const entry = snapshot.bindings.get(key);
    if (!entry) continue;
    check(Array.isArray(pair) && pair.length === 2);
    changes.push({ ...entry, value: decode(entry.field, pair[0]) });
  }
  for (const { target, field, value } of changes) target[field] = value;
  return changes.length > 0;
}

export function status({ dsp, rate, block, audio }) {
  check([dsp, rate, block].every(n => Number.isFinite(n) && n >= 0) && typeof audio === 'boolean');
  return { dsp, rate, block, audio };
}

const db = n => Math.round((n * 66 / 255 - 60) * 10) / 10;
export function meters({ order }, frame) {
  if (frame[0] !== 1) return null; // Stem meters have a separate format.
  check(frame.length === 1 + 3 * order.length);
  const levels = {};
  let pos = 1;
  for (const id of order) {
    levels[id] = { l: db(frame[pos++]), r: db(frame[pos++]), muted: Boolean(frame[pos++] & 1) };
  }
  return levels;
}
