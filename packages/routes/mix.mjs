// SPDX-License-Identifier: AGPL-3.0-only
// State shared by the console, canvas and observer. A slot belongs to one snapshot.
export const channels = mix => [...mix.inputs, ...mix.buses];
export const enabledEdges = mix => mix.edges.filter(edge => edge.enabled);

export function graph(mix) {
  return { nodes: channels(mix), edges: enabledEdges(mix) };
}

// A source description is a visual hint, never authorization to write to a device.
// Deliberately drop focus across transports, on duplicates, and for unbound inputs.
// Hydra doesn't report a comparable destination property for a bus.
export function followSource(before, after, selected) {
  if (!before || !after || !selected) return null;
  const src = before.inputs.find(input => input.id === selected)?.src;
  if (!src?.trim() || src === '- none -') return null;
  const match = input => input.src === src;
  if (before.inputs.filter(match).length !== 1) return null;
  const candidates = after.inputs.filter(match);
  return candidates.length === 1 ? candidates[0].id : null;
}

// A scene can restore sends by slot while a moved source stays in its new slot.
// Save only the configured sources at each complete snapshot. A parameter
// delta may already refer to a new slot order before the labels catch up.
export function compareFeeds(mix, previous = new Map()) {
  const sources = new Map(mix.inputs.map(input => {
    const unique = followSource(mix, mix, input.id);
    return [input.id, JSON.stringify([input.src, unique ? null : input.id])];
  }));
  const feeds = new Map(mix.buses.map(bus => [bus.id, []]));
  for (const edge of enabledEdges(mix)) feeds.get(edge.destinationNode).push(sources.get(edge.sourceNode));
  const current = new Map([...feeds].map(([id, names]) => [id, JSON.stringify(names.sort())]));
  const changed = [];
  for (const [id, value] of current) {
    if (previous.has(id) && previous.get(id) !== value) changed.push(id);
  }
  return { current, changed };
}

export const hasSoloConflict = input => Boolean(!input.local && input.mute && input.solo);

// Signal gates in Hydra v0.8.8. This predicts the strip/bus settings only.
// A configured path is not proof of end-to-end audio or of privacy.
const soloActive = mix => mix.inputs.some(other => other.solo && (!other.local || other.target));
export function inputGate(mix, input) {
  return gateFor(input, soloActive(mix));
}

function gateFor(input, solo) {
  if (input.local && !input.target) return 'unassigned';
  // In our own engine a solo may narrow a mix, but can never reopen a mute.
  // Keep the observer faithful to the different upstream behavior.
  if (input.local && input.mute) return 'muted';
  if (solo) {
    if (!input.solo) return 'otherSolo';
  } else if (input.mute) return 'muted';
  return input.gain <= -60 ? 'faderOff' : 'open';
}

// Compute gates once per strip. Keep them local to this pass because a mix
// can change in place between two fader events, even within a single frame.
export function visitRoutes(mix, visit) {
  const solo = soloActive(mix);
  const inputs = new Map(), buses = new Map();
  for (const input of mix.inputs) inputs.set(input.id,{input,gate:gateFor(input,solo)});
  for (const bus of mix.buses) buses.set(bus.id,bus);
  for (const edge of mix.edges) {
    const {input,gate} = inputs.get(edge.sourceNode);
    const bus = buses.get(edge.destinationNode);
    let reason = 'open';
    if (!edge.enabled) reason = 'disconnected';
    else if (gate !== 'open') reason = gate;
    else if (edge.gain <= -60) reason = 'sendOff';
    else if (bus.local && !bus.target) reason = 'unassigned';
    else if (bus.mute) reason = 'busMuted';
    else if (bus.gain <= -60) reason = 'busOff';
    else if (input.local && (edge.rackClosed || bus.rackClosed)) reason = 'fxClosed';
    visit(edge,input,bus,reason);
  }
}

export function trace(mix) {
  const paths = [];
  visitRoutes(mix, (edge,input,bus,reason) => {
    paths.push({ ...edge, input, bus, reason, open: reason === 'open' });
  });
  return paths;
}

export function warnings(mix) {
  const items = [];
  for (const id of mix.changedFeeds ?? []) items.push({ kind: 'feedsChanged', id });
  if (mix.monitor && mix.buses.some(bus => bus.listened)) {
    items.push({ kind: 'monitorOverride', id: mix.buses.find(bus => bus.listened).id });
  }
  for (const input of mix.inputs) {
    if (hasSoloConflict(input)) items.push({ kind: 'soloConflict', id: input.id });
  }
  // Only the sandbox carries an explicit call-return role. Never infer it from a real app name.
  if (mix.inputs.some(input => !input.local && input.role === 'return')) {
    visitRoutes(mix,(edge,input,bus)=>{
      if (!input.local && edge.enabled && input.role === 'return' && bus.role === 'chat')
        items.push({ kind: 'echoRisk', id: input.id });
    });
  }
  return items;
}

// The engine uses a JUCE skewed fader with its centre at −15 dB.
const skew = Math.log(0.5) / Math.log(45 / 72);
export const faderPosition = db => Math.pow((db + 60) / 72, skew);
export function faderDb(n) {
  const tenths = Math.round((Math.pow(n, 1 / skew) * 72 - 60) * 10);
  return tenths === 0 ? 0 : tenths / 10;
}
