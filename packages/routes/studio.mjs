// SPDX-License-Identifier: AGPL-3.0-only
import { channels, trace } from './mix.mjs';

export const limits = { inputs: 8, outputs: 4, scenes: 24 };
const colors = ['mic','game','music','return','input','game','music','return'];
const outputs = ['monitor','chat','music','game'];
const guard = valid => { if (!valid) throw Error('Invalid studio settings'); };
const count = (n, max) => Number.isInteger(n) && n > 0 && n <= max;
const scalar = (n, min, max) => Number.isFinite(n) && n >= min && n <= max;
const switches = ['highPass','gate','compressor'];
export const cleanName = value => String(value ?? '').replace(/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu, '').trim().slice(0, 40);
const validTarget = (item, value) => typeof value === 'string' &&
  (!value || (item.kind === 'input' ? /^(?:[il]:[a-f0-9]{64}|a:\d{1,10}:\d{1,20})$/ : /^o:[a-f0-9]{64}$/).test(value));

export function studioMix(n = 4, m = 2, probe = false) {
  guard(count(n, limits.inputs) && count(m, limits.outputs));
  const inputs = Array.from({ length: n }, (_, i) => ({
    local: true, id: 'in' + (i + 1), kind: 'input', role: colors[i], alias: '', src: '',
    titleKey: ['mic','game','music','return'][i] || ('input' + (i + 1)), probeKey: probe ? 'signal' + (i + 1) : '',
    target: probe ? 'probe' + i : '', gain: probe ? -2 - i : -6, mute: false, pan: 0, solo: false,
    highPass: false, gate: false, compressor: false
  }));
  const buses = Array.from({ length: m }, (_, j) => ({
    local: true, id: 'bus.A' + (j + 1), code: 'A' + (j + 1), label: 'A' + (j + 1),
    kind: 'physicalOutput', role: outputs[j], alias: '', src: '',
    titleKey: ['monitor','chat','bus3','bus4'][j], probeKey: probe ? 'silentOutput' : '',
    target: probe ? 'null' + j : '', gain: -6, mute: false
  }));
  const edges = inputs.flatMap((input, i) => buses.map((bus, j) => ({
    id: input.id + ':' + bus.code, sourceNode: input.id, destinationNode: bus.id,
    enabled: probe && (j === 0 ? i !== 0 : i === 0 || i === 2), gain: 0
  })));
  return { inputs, buses, edges, probe };
}

// Resizing retains the same slot and bus identities. Changing a device removes
// every send touching it, including ones hidden by a mute or a solo.
export function configure(mix, inputs, buses) {
  guard(!mix.probe);
  const next = studioMix(inputs.length, buses.length);
  const old = new Map(channels(mix).map(item => [item.id, item]));
  const altered = new Set();
  const values = [...inputs, ...buses];
  for (const [index, item] of channels(next).entries()) {
    const { target, alias, src } = values[index];
    guard(validTarget(item, target));
    const previous = old.get(item.id);
    if (previous?.target === target) Object.assign(item, previous);
    else altered.add(item.id);
    item.target = target;
    item.alias = cleanName(alias);
    item.src = target ? String(src ?? '').slice(0, 260) : '';
  }
  const edges = new Map(mix.edges.map(edge => [edge.id, edge]));
  for (const edge of next.edges) {
    if (!altered.has(edge.sourceNode) && !altered.has(edge.destinationNode)) Object.assign(edge, edges.get(edge.id));
  }
  return next;
}

export function routingIssue(mix, available) {
  if (mix.probe) return '';
  const seen = new Set();
  for (const { target } of channels(mix)) {
    if (!target) continue;
    if (available && !available.has(target)) return 'missingDevice';
    const key = target.replace(/^l:/,'o:');
    if (seen.has(key)) return target.startsWith('o:') && mix.inputs.some(input => input.target === 'l:' + target.slice(2))
      ? 'feedbackLoop' : 'duplicateDevice';
    seen.add(key);
  }
  if (!mix.inputs.some(item => item.target) || !mix.buses.some(item => item.target)) return 'needDevices';
  if (!trace(mix).some(path => path.enabled && path.bus.target && path.input.target)) return 'needSend';
  return '';
}

// The renderer owns route semantics. Native code only accepts a fixed-size
// matrix of finite, bounded multipliers for the current stream generation.
export function plan(mix) {
  const sends = trace(mix).map(path => {
    if (!path.open) return [0, 0];
    const level = 10 ** ((path.input.gain + path.gain + path.bus.gain) / 20);
    const pan = path.input.pan / 100;
    return [level * Math.min(1, 1 - pan), level * Math.min(1, 1 + pan)];
  });
  const processing = mix.inputs.map(input => switches.map(key => input[key]));
  return { sends, processing };
}

export const targets = mix => ({
  inputs: mix.inputs.map(item => item.target), outputs: mix.buses.map(item => item.target)
});

// A scene is an explicit local save. Persist no labels obtained from the host,
// process references, transport state, meters or access codes. A process must
// be reselected and its sends reconnected, even within the same Windows login.
export function saveScene(mix, title) {
  guard(!mix.probe && typeof title === 'string' && cleanName(title));
  const transient = new Set(mix.inputs.filter(item => item.target.startsWith('a:')).map(item => item.id));
  const strip = item => ({
    target: transient.has(item.id) ? '' : item.target, alias: cleanName(item.alias), gain: item.gain, mute: item.mute
  });
  return {
    v: 1, title: cleanName(title),
    inputs: mix.inputs.map(item => ({ ...strip(item), pan: item.pan, solo: transient.has(item.id) ? false : item.solo,
      highPass: item.highPass, gate: item.gate, compressor: item.compressor })),
    outputs: mix.buses.map(strip),
    sends: mix.edges.map(edge => ({ enabled: !transient.has(edge.sourceNode) && edge.enabled, gain: edge.gain }))
  };
}

export function loadScene(data) {
  guard(data?.v === 1 && typeof data.title === 'string' && cleanName(data.title) && data.title === cleanName(data.title));
  const { inputs, outputs, sends } = data;
  guard(Array.isArray(inputs) && Array.isArray(outputs) && Array.isArray(sends));
  const mix = studioMix(inputs.length, outputs.length);
  guard(sends.length === mix.edges.length);
  const fields = (item, source, keys) => {
    guard(scalar(source.gain,-60,12));
    item.gain = source.gain;
    for (const key of keys) {
      guard(typeof source[key] === 'boolean');
      item[key] = source[key];
    }
  };
  const records = [...inputs, ...outputs];
  for (const [index, item] of channels(mix).entries()) {
    const source = records[index];
    guard(validTarget(item, source.target) && !source.target.startsWith('a:'));
    guard(typeof source.alias === 'string' && source.alias === cleanName(source.alias));
    item.alias = source.alias;
    item.target = source.target;
    if (index < inputs.length) {
      guard(scalar(source.pan,-100,100));
      item.pan = source.pan;
      fields(item, source, ['mute','solo',...switches]);
    } else fields(item, source, ['mute']);
  }
  for (const [i, edge] of mix.edges.entries()) fields(edge, sends[i], ['enabled']);
  guard(!['duplicateDevice','feedbackLoop'].includes(routingIssue(mix)));
  return mix;
}

export function readScenes(value) {
  try {
    if (!value || value.length > 500000) return [];
    const list = JSON.parse(value);
    if (!Array.isArray(list)) return [];
    return list.slice(0, limits.scenes).flatMap(data => {
      try { return [saveScene(loadScene(data), data.title)]; } catch { return []; }
    });
  } catch { return []; }
}
