// SPDX-License-Identifier: AGPL-3.0-only
import { cleanName, layouts, studioMix, validatedGate } from '../../packages/routes/studio.mjs';
import { parsePresetXml } from '../../packages/routes/preset-xml.mjs';
import { isShortcut, macroFromRequests } from './macros.mjs';
import { deriveEffects } from './voicemeeter-fx.mjs';
export { reviewEffects } from './voicemeeter-fx.mjs';

const requireValue = ok => { if (!ok) throw Error('Invalid preset'); };
const children = (parent, key) => parent.children.filter(node => node.tag === key);
function one(parent, key, required = false) {
  const items = children(parent, key);
  requireValue(items.length <= 1 && (!required || items.length === 1));
  return items[0];
}
function label(parent, key) {
  const node = one(parent, key);
  requireValue(!node?.children.length);
  return node?.text.trim() ?? '';
}
function number(node, key, fallback) {
  const value = node.attrs.get(key);
  if (value === undefined && fallback !== undefined) return fallback;
  requireValue(/^[+-]?\d{1,5}(?:\.\d{1,8})?$/.test(value));
  return Number(value);
}
function flag(node, key, fallback) {
  const value = number(node, key, fallback);
  requireValue(value === 0 || value === 1);
  return Boolean(value);
}
function gain(value) {
  requireValue(value >= -60 && value <= 12);
  return value;
}

export async function readXml(file, kind) {
  requireValue(file.size > 0 && file.size <= 2 * 1024 * 1024);
  const text = new TextDecoder('utf-8',{fatal:true}).decode(await file.arrayBuffer());
  let root, repaired = false;
  try { root = parsePresetXml(text); }
  catch {
    requireValue(kind === 'mix');
    // Some exports repeat just this opening tag. Retry once, in memory.
    const fixed = text.replace(/<VoiceMeeterParameters>\s*<VoiceMeeterParameters>/,'<VoiceMeeterParameters>');
    requireValue(fixed !== text);
    root = parsePresetXml(fixed);
    repaired = true;
  }
  requireValue(root.tag === (kind === 'mix' ? 'VBAudioVoicemeeterSettings' : 'VBAudioVoicemeeterMacroButtonMap'));
  return kind === 'mix' ? decodeMix(root,repaired) : readButtons(root);
}

// EQ cells reuse the same tag and level names. Only direct primary records
// define the topology. Repeated auxiliary records are keyed separately.
function records(parent, tag, field) {
  const table = new Map();
  for (const node of children(parent,tag)) {
    if (field && !node.attrs.has(field)) continue;
    const index = number(node,'index');
    requireValue(Number.isInteger(index) && index >= 1 && index <= 8 && !table.has(index));
    table.set(index,node);
  }
  return table;
}
function decodeMix(root, repaired) {
  const block = one(root,'VoiceMeeterParameters',true);
  requireValue(!one(block,'VoiceMeeterParameters'));
  const inputs = records(block,'Strip','dblevel'), buses = records(block,'Bus','dblevel');
  const layout = [...layouts].find(([, [p,v]]) => p + v === inputs.size &&
    buses.size === (inputs.size === 3 ? 2 : inputs.size))?.[0];
  requireValue(layout);
  const mix = studioMix(inputs.size,buses.size,false,layout);
  const [physical] = layouts.get(layout);
  const gate = records(block,'StripGate'), fx = records(block,'Strip','audibility_g');
  const devices = one(root,'VoiceMeeterDeviceConfiguration');
  const hints = new Map();
  for (const [items,table,tag,n] of [[mix.inputs,inputs,'Strip',physical],
    [mix.buses,buses,'Bus',layout === 'Standard' ? 1 : physical]]) {
    const isInput = tag === 'Strip';
    const hardware = devices && records(devices,isInput ? 'InputDev' : 'OutputDev');
    items.forEach((item,i) => {
      const k = i+1, node = table.get(k);
      requireValue(node);
      const suffix = k <= n ? tag + k : 'Virtual' + tag + (k-n);
      item.alias = cleanName(label(block,'Label' + suffix));
      item.pending = true;
      const hint = k <= n && hardware?.get(k)?.attrs.get('name')?.trim();
      if (hint && hint !== '-') hints.set(item.id,hint.slice(0,260));
      item.gain = gain(number(node,'dblevel'));
      item.mute = flag(node,'mute');
      const mono = number(node,'mono',0);
      requireValue((isInput ? [0,1] : [0,1,2]).includes(mono));
      item.mono = mono === 1;
      if (!isInput) {
        item.swap = mono === 2;
        requireValue(number(node,'BusMode',0) === 0);
        return;
      }
      item.solo = flag(node,'solo',0);
      const panel = fx.get(k);
      if (panel) {
        item.gate = number(panel,'audibility_g',0) > 0;
        item.compressor = number(panel,'audibility_c',0) > 0;
      }
      const g = gate.get(k);
      if (item.gate && g) item.gateParams = validatedGate({
        threshold:number(g,'thresin'), attack:number(g,'attack'), hold:number(g,'hold'),
        release:number(g,'release'), damping:number(g,'damping')
      });
      mix.buses.forEach(({code},j) => {
        const edge = mix.edges[i * buses.size + j];
        const key = 'bus' + code.toLowerCase().replace(/1$/,'');
        edge.enabled = flag(node,key,0);
        // Layer gains are absolute fader levels. The engine adds a relative trim.
        const layer = gain(number(node,'layer' + (j+1),item.gain));
        edge.gain = gain(Math.round((layer - item.gain) * 10000) / 10000);
      });
    });
  }
  const network = one(root,'VBANConfiguration');
  const vban = network && one(network,'VBAN')?.attrs.get('status') === '1';
  const effects=deriveEffects(block,mix,{one,number});
  return { mix, repaired, vban, hints, effects };
}

function shortcut(node) {
  const code = number(node,'key',0);
  if (!code) return '';
  requireValue(Number.isInteger(code));
  const key = code >= 1 && code <= 10 ? String(code - 1) :
    code >= 11 && code <= 36 ? String.fromCharCode(65 + code - 11) :
    code >= 37 && code <= 46 ? 'Num' + (code - 37) :
    code >= 53 && code <= 64 ? 'F' + (code - 52) : '?';
  return (flag(node,'ctrl',0) ? 'Ctrl+' : '') + (flag(node,'shift',0) ? 'Shift+' : '') +
    (flag(node,'alt',0) ? 'Alt+' : '') + key;
}
function readButtons(root) {
  const nodes = children(one(root,'MacroButtonConfiguration',true),'MacroButton');
  requireValue(nodes.length && nodes.length <= 256);
  const definitions = [];
  let rejected = 0;
  for (const node of nodes) {
    try {
      const on = label(node,'MB_OnRequest'), off = label(node,'MB_OffRequest');
      if (!on && !off && !label(node,'MB_InitRequest')) continue;
      requireValue(number(node,'type') === 1 && on && off);
      definitions.push({title:label(node,'MB_Name'),key:shortcut(node),on,off});
    } catch { rejected++; }
  }
  return { definitions, rejected };
}

// Imported definitions never become executable text. Only a complete, validated
// ON/OFF pair may become a local action, and initial requests are discarded.
export function mapButtons(mix, source) {
  const buttons = [], keys = new Set();
  let skipped = source.rejected, unbound = 0;
  for (const def of source.definitions) {
    try {
      requireValue(buttons.length < 12);
      const button = macroFromRequests(mix,{...def,key:''});
      if (def.key) {
        if (isShortcut(def.key) && !keys.has(def.key)) {
          keys.add(def.key);
          button.key = def.key;
        } else unbound++;
      }
      buttons.push(button);
    } catch { skipped++; }
  }
  return { buttons, skipped, unbound };
}
