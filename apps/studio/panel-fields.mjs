// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';

// Unstyled layouts fit the original 256 character envelope. Only a local
// layout save can use 512. Uppercase M/G are the view-only variants.
export const fields = {
  mute:    {code:'m', scope:'channel', write:true, name:['静音','Mute']},
  gain:    {code:'g', scope:'channel', write:true, name:['增益','Gain'], unit:'dB', range:[-60,12]},
  peak:    {code:'p', scope:'channel', meter:true, name:['峰值','Peak'], unit:'dBFS', range:[-60,6]},
  stereo:  {code:'s', scope:'channel', meter:true, name:['双声道','Stereo'], unit:'dBFS', range:[-60,6]},
  clip:    {code:'c', scope:'channel', meter:true, name:['削波风险','Clip risk']},
  reduction:{code:'R', scope:'input', meter:true, name:['增益衰减','Gain reduction'], unit:'dB', range:[-60,0]},
  paths:   {code:'a', scope:'channel', name:['路径','Paths']},
  send:    {code:'t', scope:'send', name:['发送状态','Send'], unit:'dB', range:[-60,12]},
  effects: {code:'f', scope:'rack', name:['效果链','Effects']},
  record:  {code:'r', scope:'studio', name:['录音状态','Recording']},
  keys:    {code:'k', scope:'studio', name:['快捷键','Shortcuts']},
  load:    {code:'u', scope:'studio', meter:true, name:['引擎负载','Engine load'], unit:'%', range:[0,100]}
};

// The ordered parameter definitions belong to the workflow compiler.
// Only a slot index selects a parameter. The optional local caption cannot
// supply a unit, setting or command, or change a binding.
const width = Math.max(...Object.values(catalog).map(spec=>spec.params.length));
for (let i=0;i<width;i++) fields['param'+i] = {code:'v'+i,scope:'processor',index:i};
export const processor = id=>typeof id==='string' && /^x[1-9a-z][0-9a-z]{0,8}$/.test(id);
export function parameter(field,kind) {
  if (!Object.hasOwn(fields,field) || fields[field].scope!=='processor' || !Object.hasOwn(catalog,kind)) return;
  return catalog[kind].params[fields[field].index];
}

export const slot = id=>typeof id==='string' && /^(?:in[1-8]|bus\.(?:A[1-5]|B[1-3]))$/.test(id);
export const send = id=>typeof id==='string' && /^in[1-8]:(?:A[1-5]|B[1-3])$/.test(id);
export function accepts(field,id) {
  if (typeof field !== 'string' || !Object.hasOwn(fields,field)) return false;
  switch (fields[field].scope) {
    case 'channel': return slot(id);
    case 'input': return /^in[1-8]$/.test(id);
    case 'studio': return id==='studio';
    case 'send': return send(id);
    case 'rack': return send(id) || (slot(id) && id.startsWith('bus.'));
    case 'processor': return processor(id);
  }
  return false;
}
export const liveCard = card=>card.id && fields[card.field].meter;
const codes = new Map(Object.entries(fields).map(([field,spec])=>[spec.code,field]));
export function validLook(look) {
  return Array.isArray(look) && look.length===2 &&
    typeof look[0]==='string' && look[0].length<=12 && /^[\p{L}\p{N}\p{M} ._-]*$/u.test(look[0]) &&
    ['s','m','l'].includes(look[1]);
}
export function decodeCard(card) {
  if (!Array.isArray(card) || (card.length!==2 && !(card.length===3 && validLook(card[2])))) return null;
  const [ref,code,look] = card;
  const locked=code==='M' || code==='G';
  const field=codes.get(locked ? code.toLowerCase() : code);
  if (!field) return null;
  const entry=[ref,field,locked || !fields[field].write];
  if (look) entry.push(look);
  return entry;
}
export function encodeCard({ref,field,readOnly,look}) {
  const spec = fields[field];
  const entry=[ref,spec.write && readOnly ? spec.code.toUpperCase() : spec.code];
  if (look && (look[0].trim() || look[1]!=='m')) entry.push([look[0].trim(),look[1]]);
  return entry;
}
