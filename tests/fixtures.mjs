// SPDX-License-Identifier: AGPL-3.0-only
// Purely synthetic Hydra Remote frames. Deliberately sparse slots and a non-natural order.
const gain = { n: 0.7642, v: '0.0 dB', d: 0.7642, k: 'c' };
const toggle = enabled => ({ n: +enabled, v: enabled ? 'On' : 'Off', d: 0, k: 't' });

export function wire({ full = false, connected = true } = {}) {
  const slots = full ? Array.from({ length: 16 }, (_, i) => i) : [4, 1];
  const targets = full ? slots : [8, 0];
  const inputs = slots.map(i => ({
    i, id: 'in' + (i + 1), name: i === 1 ? 'Voice' : 'Strip ' + (i + 1),
    src: connected ? 'Hydra Virtual ' + (i + 1) : '- none -'
  }));
  const buses = targets.map(i => {
    const hw = i < 8;
    const n = i % 8 + 1;
    return { i, code: (hw ? 'A' : 'B') + n, label: (hw ? 'H' : 'V') + n,
      hw, name: (hw ? 'Monitor ' : 'Voice mix ') + n, icon: '' };
  });
  const params = { 'mon.on': toggle(false) };
  for (const { id, i } of inputs) {
    params[id + '.gain'] = { ...gain };
    params[id + '.solo'] = toggle(false);
    params[id + '.mute'] = toggle(false);
    params[id + '.pan'] = { n: 0.5, v: '0.0', d: 0.5, k: 'c' };
    for (const { code } of buses) {
      params[id + '.route.' + code] = toggle(full || code === (i === 1 ? 'B1' : 'A1'));
      params[id + '.send.' + code] = { ...gain };
    }
  }
  for (const { code } of buses) {
    params['bus.' + code + '.gain'] = { ...gain };
    params['bus.' + code + '.mute'] = toggle(false);
    params['bus.' + code + '.sel'] = toggle(false);
  }
  return {
    t: 'state', inputs, buses, params, scene: 0, scenes: ['Lab', 'Unused private name'],
    version: '0.8.8', name: 'Not for display', apk: false
  };
}

export const meterFrame = Uint8Array.from([1, 60, 61, 0, 209, 186, 1, 255, 0, 0, 115, 112, 0]);
export const engineInfo = { t: 's', audio: true, rate: 48000, block: 256, dsp: 0.028 };
