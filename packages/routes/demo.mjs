// SPDX-License-Identifier: AGPL-3.0-only
import { inputGate, trace } from './mix.mjs';

// Everything here is synthetic and private to one tab. No Web Audio or microphone API.
export function demoMix(scene = 'call') {
  const inputs = [
    ['in2', 'mic', 'Microphone', 'USB · 1/2', -2.5, 0],
    ['in3', 'game', 'Game', 'Game.exe', -9, 0],
    ['in5', 'music', 'Music', 'Player.exe', -6, 0],
    ['in6', 'return', 'Voice return', 'Chat.exe', -4, 0]
  ].map(([id, role, name, src, gain, pan]) => ({
    id, kind: 'input', role, name, src, gain, pan, mute: false, solo: false
  }));
  const buses = [
    { id: 'bus.A1', code: 'A1', label: 'H1', role: 'monitor', name: 'Headphones',
      kind: 'physicalOutput', gain: -3, mute: false },
    { id: 'bus.B1', code: 'B1', label: 'V1', role: 'chat', name: 'Voice mix',
      kind: 'virtualCaptureSink', gain: 0, mute: false }
  ];
  const edges = inputs.flatMap(input => buses.map(bus => {
    const toChat = bus.role === 'chat';
    const shared = input.role === 'music' && toChat;
    return {
      id: input.id + ':' + bus.code, sourceNode: input.id, destinationNode: bus.id,
      enabled: toChat ? input.role === 'mic' || (shared && scene === 'share') : input.role !== 'mic',
      gain: shared ? -9 : 0
    };
  }));
  if (scene === 'solo') inputs[0].solo = inputs[0].mute = true;
  return { inputs, buses, edges, scene, version: '' };
}

const peak = value => Math.round(Math.max(-60, Math.min(6, value)) * 10) / 10;
const pulse = (t, speed) => (1 + Math.sin(t * speed)) / 2;

// Visual activity only. Metering stays pre-mute on a strip. Bus levels account
// for send gain, pan, solo and mute but are not a simulation of DSP or clipping.
export function demoLevels(mix, t) {
  const levels = {};
  for (const [i, input] of mix.inputs.entries()) {
    const u = t + i * 3.3;
    const envelope = 4 * pulse(u, 8.4) + 3 * pulse(u, 4.2) + 9 * pulse(u, 2.7);
    const pause = (i === 0 || i === 3) ? 23 * pulse(u, 1.9) ** 6 : 0;
    const signal = input.gain - 4 - envelope - pause;
    const left = signal - 2 * pulse(u, 5) + 20 * Math.log10(Math.min(1, 1 - input.pan / 100));
    const right = signal - 3 * pulse(u, 7) + 20 * Math.log10(Math.min(1, 1 + input.pan / 100));
    levels[input.id] = { l: peak(left), r: peak(right), muted: inputGate(mix, input) !== 'open' };
  }
  const paths = trace(mix);
  for (const bus of mix.buses) {
    const feeds = paths.filter(p => p.bus === bus && p.enabled && p.gain > -60 && !levels[p.input.id].muted);
    const sum = side => peak(bus.gain + 10 * Math.log10(feeds.reduce((total, path) => {
      const value = levels[path.input.id][side];
      return value <= -60 ? total : total + 10 ** ((value + path.gain) / 10);
    }, 0)));
    levels[bus.id] = { l: bus.gain <= -60 ? -60 : sum('l'), r: bus.gain <= -60 ? -60 : sum('r'), muted: bus.mute };
  }
  return levels;
}
