// SPDX-License-Identifier: AGPL-3.0-only
import { channels, trace, visitRoutes } from './mix.mjs';
import { assignRacks, detachMissingFeeds, rackPlan } from './workflow.mjs';
import { cleanMacros, createMacro, rebindMacros } from '../../apps/studio/macros.mjs';

export const limits = { inputs: 8, outputs: 8, scenes: 24 };
export const layouts = new Map([
  ['Potato', [5,3]], ['Banana', [3,2]], ['Standard', [2,1]]
]);
const colors = ['mic','game','music','return','input','game','music','return'];
const outputs = ['monitor','chat','music','game','monitor','chat','chat','chat'];
const guard = valid => { if (!valid) throw Error('Invalid studio settings'); };
const count = (n, max) => Number.isInteger(n) && n > 0 && n <= max;
const scalar = (n, min, max) => Number.isFinite(n) && n >= min && n <= max;
const switches = ['highPass','gate','compressor'];
export const cleanName = value => String(value ?? '').replace(/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu, '').trim().slice(0, 40);
const validTarget = (item, value) => typeof value === 'string' &&
  (!value || (item.kind === 'input' ? /^(?:m:player|[il]:[a-f0-9]{64}|a:\d{1,10}:\d{1,20})$/ : /^o:[a-f0-9]{64}$/).test(value));

export function studioMix(n = 4, m = 2, probe = false, layout = '') {
  guard(count(n, limits.inputs) && count(m, limits.outputs));
  guard(layout === '' || layouts.has(layout));
  const [physical, virtual] = layouts.get(layout) ?? [5,3];
  if (layout) guard(n === physical + virtual && m === (layout === 'Standard' ? 2 : n));
  const hardware = layout === 'Standard' ? 1 : physical;
  const inputs = Array.from({ length: n }, (_, i) => ({
    local: true, id: 'in' + (i + 1), kind: 'input', role: colors[i], alias: '', src: '',
    titleKey: layout ? (i < physical ? 'input' + (i + 1) : 'vmInput' + (i - physical + 1)) :
      ['mic','game','music','return'][i] || ('input' + (i + 1)), probeKey: probe ? 'signal' + (i + 1) : '',
    target: probe ? 'probe' + i : '', gain: probe ? -2 - i : -6, mute: false, pan: 0, solo: false,
    highPass: false, gate: false, compressor: false, mono:false
  }));
  const buses = Array.from({ length: m }, (_, j) => {
    const code = j < hardware ? 'A' + (j+1) : 'B' + (j-hardware+1);
    return {
      local:true, id:'bus.' + code, code, label:code, mono:false, swap:false,
      kind:'physicalOutput', role:layout ? j < hardware ? 'monitor' : 'chat' : outputs[j], alias:'', src:'',
      titleKey: layout ? (j < hardware ? 'vmHardware' : 'vmVirtual') :
        ['monitor','chat'][j] || 'bus' + (j+1), probeKey:probe ? 'silentOutput' : '',
      target:probe ? 'null' + j : '', gain:-6, mute:false
    };
  });
  const edges = inputs.flatMap((input, i) => buses.map((bus, j) => ({
    id: input.id + ':' + bus.code, sourceNode: input.id, destinationNode: bus.id,
    enabled: probe && (j === 0 ? i !== 0 : i === 0 || i === 2), gain: 0
  })));
  return { inputs, buses, edges, probe, layout };
}

// Run the imported topology against test signals without passing a device
// identifier, application reference or macro to the audio bridge.
export function testMix(mix) {
  if (!mix.layout && !mix.macros?.length && !mix.racks) return studioMix(4,2,true);
  const trial = structuredClone(mix);
  trial.probe = true;
  const simulated = channels(studioMix(mix.inputs.length,mix.buses.length,true,mix.layout));
  channels(trial).forEach((item,i) => Object.assign(item, {
    src:'', target:simulated[i].target, probeKey:simulated[i].probeKey
  }));
  if (!mix.layout && mix.racks && !mix.edges.some(e=>e.enabled)) {
    // An unassigned draft with effects can still exercise the in-memory path.
    for (const edge of trial.edges) edge.enabled=Boolean(mix.racks[edge.id] || mix.racks[edge.destinationNode]);
  }
  if (mix.macros) trial.macros = cleanMacros(mix).map(button => createMacro(trial,button));
  return trial;
}

// Resizing retains the same slot and bus identities. Changing a device removes
// every send touching it, including ones hidden by a mute or a solo.
export function configure(mix, inputs, buses) {
  guard(!mix.probe);
  const next = studioMix(inputs.length, buses.length, false, mix.layout);
  const old = new Map(channels(mix).map(item => [item.id, item]));
  const altered = new Set();
  const values = [...inputs, ...buses];
  for (const [index, item] of channels(next).entries()) {
    const { target, alias, src } = values[index];
    guard(validTarget(item, target));
    const previous = old.get(item.id);
    if (previous?.target === target || (previous?.pending && !previous.target)) Object.assign(item, previous);
    else {
      altered.add(item.id);
      // Rebinding clears routes and controls. Never lift a user's hard mute.
      if (previous?.mute) item.mute = true;
    }
    if (target) delete item.pending;
    item.target = target;
    item.alias = cleanName(alias);
    item.src = target ? String(src ?? '').slice(0, 260) : '';
  }
  const edges = new Map(mix.edges.map(edge => [edge.id, edge]));
  for (const edge of next.edges) {
    if (!altered.has(edge.sourceNode) && !altered.has(edge.destinationNode)) Object.assign(edge, edges.get(edge.id));
  }
  if (mix.racks) {
    const retained={};
    const rebound=id=>altered.has(id) && old.get(id)?.target;
    for (const bus of next.buses) if (!rebound(bus.id) && mix.racks[bus.id]) retained[bus.id]=mix.racks[bus.id];
    for (const e of next.edges) if (!rebound(e.sourceNode) && !rebound(e.destinationNode) && mix.racks[e.id])
      retained[e.id]=mix.racks[e.id];
    assignRacks(next,detachMissingFeeds(mix,retained));
  }
  if (mix.macros?.length) next.macros = rebindMacros(mix,next);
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
  const sends = [];
  visitRoutes(mix, (edge,input,bus,reason) => {
    if (reason !== 'open') { sends.push([0,0]); return; }
    const level = 10 ** ((input.gain + edge.gain + bus.gain) / 20);
    const pan = input.pan / 100;
    sends.push([level * Math.min(1, 1 - pan), level * Math.min(1, 1 + pan)]);
  });
  const processing = mix.inputs.map(input => {
    const row = switches.map(key => input[key]);
    if (input.mono || input.gateParams) row.push(Boolean(input.mono),false);
    if (input.gateParams) row.push(input.gateParams);
    return row;
  });
  const racks=rackPlan(mix);
  return { sends, processing, ...(racks.length?{racks}:{}),
    busMono:mix.buses.map(bus => bus.mono), busSwap:mix.buses.map(bus => bus.swap) };
}

export const targets = mix => ({
  inputs: mix.inputs.map(item => item.target), outputs: mix.buses.map(item => item.target)
});

const gateRanges = { threshold:[-60,-10], attack:[0,1000], hold:[0,5000], release:[0,5000], damping:[-60,-10] };
export function validatedGate(data) {
  const result = {};
  for (const [key,[min,max]] of Object.entries(gateRanges)) {
    guard(scalar(data?.[key],min,max));
    result[key] = data[key];
  }
  return result;
}

// A scene is an explicit local save. Persist no labels obtained from the host,
// process references, transport state, meters or access codes. A process must
// be reselected and its sends reconnected, even within the same Windows login.
export function saveScene(mix, title) {
  guard(!mix.probe && typeof title === 'string' && cleanName(title));
  const transient = new Set(mix.inputs.filter(item => item.target.startsWith('a:')).map(item => item.id));
  const strip = item => ({
    target: transient.has(item.id) ? '' : item.target, alias: cleanName(item.alias), gain: item.gain, mute: item.mute,
    mono:item.mono, ...(item.swap ? {swap:true} : {}), ...(item.pending && !item.target ? {pending:true} : {}),
    ...(item.gateParams ? {gateParams:validatedGate(item.gateParams)} : {})
  });
  const racks=mix.racks && Object.fromEntries(Object.entries(mix.racks).filter(([id])=>
    !transient.has(id.split(':')[0])));
  if (racks) rackPlan({...mix,racks});
  return {
    v: 1, title: cleanName(title), layout:mix.layout,
    ...(racks && Object.keys(racks).length ? {racks:structuredClone(racks)} : {}),
    ...(mix.macros?.length ? {macros:cleanMacros(mix,{forSave:true})} : {}),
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
  const mix = studioMix(inputs.length, outputs.length, false, data.layout);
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
    item.mono = source.mono === true;
    if (source.pending === true && mix.layout && !item.target) item.pending = true;
    if (index < inputs.length) {
      if (source.gateParams) item.gateParams = validatedGate(source.gateParams);
      guard(scalar(source.pan,-100,100));
      item.pan = source.pan;
      fields(item, source, ['mute','solo',...switches]);
    } else {
      item.swap = source.swap === true;
      guard(!(item.swap && item.mono));
      fields(item, source, ['mute']);
    }
  }
  for (const [i, edge] of mix.edges.entries()) fields(edge, sends[i], ['enabled']);
  guard(!['duplicateDevice','feedbackLoop'].includes(routingIssue(mix)));
  if (data.racks!==undefined) {
    guard(data.racks && typeof data.racks==='object' && !Array.isArray(data.racks));
    assignRacks(mix,data.racks);
  }
  if (data.macros?.length) mix.macros = cleanMacros({...mix,macros:data.macros});
  return mix;
}

export function readScenes(value) {
  try {
    if (!value || value.length > 1500000) return [];
    const list = JSON.parse(value);
    if (!Array.isArray(list)) return [];
    return list.slice(0, limits.scenes).flatMap(data => {
      try { return [saveScene(loadScene(data), data.title)]; } catch { return []; }
    });
  } catch { return []; }
}
