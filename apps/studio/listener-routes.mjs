// SPDX-License-Identifier: AGPL-3.0-only
import { trace } from '../../packages/routes/mix.mjs';
import { limits, plan } from '../../packages/routes/studio.mjs';
import { db, esc, name, secondaryLabel, tag } from '../console/ui.mjs';
import { listenerPolicy } from './interview.mjs';

export const listenerMessages={
  byListener:['按听众','By listener'],
  listenerBus:['听众输出','Listener output'],
  listenerMatrix:['矩阵 L / R','Matrix L / R'],
  listenerCheck:['隔离检查','Isolation'],
  listenerUnknown:['不可判','Unknown'],
  listenerWhole:['混合来源不可拆分','Mixed source · cannot split'],
  listenerSelf:['排除本人','Exclude self'],
  listenerReturn:['整路排除 OBS 回传','Exclude entire OBS return'],
  listenerKeep:['保留原发送规则','Original routing'],
  listenerRisk:['回传未隔离','Return not isolated'],
  listenerInvalid:['无法核对发送或通道身份，隔离不可判。','Cannot verify the routes or channel identities. Isolation unknown.'],
  listenerNote:['只读配置。左右增益包含输入、发送、总线和声像，不代表实际收听。','Read-only setup. Left and right gains include input, send, bus and pan. Sound at the receiver is unverified.'],
  listenerTrial:['隔离列只说明采访 A/B 的规则。嘉宾预览排除本人和未经核实的整路 OBS 回传，原矩阵不变。','Isolation applies only to Interview A/B. Guest previews exclude self and the entire unverified OBS return. The matrix stays unchanged.'],
  listenerUnverified:['输出不能证明听众身份，无法判断是否含本人。应用和回环可能混有其他声音，不能单独移除。','An output does not identify a listener. Self-return is unknown. App and loopback audio may contain other voices that cannot be separated.']
};

const gainOk=row=>Number.isFinite(row?.gain) && row.gain>=-60 && row.gain<=12 &&
  (row.rackClosed===undefined || typeof row.rackClosed==='boolean');
const slotOk=row=>gainOk(row) && row.local===true && typeof row.mute==='boolean' && typeof row.target==='string';

// The configured matrix and the private Interview mask answer different questions.
// Neither a device key nor a role, alias or output number identifies a real guest.
export function validListenerMatrix(mix) {
  const {inputs,buses,edges}=mix;
  if (!Array.isArray(inputs) || !inputs.length || inputs.length>limits.inputs ||
      !Array.isArray(buses) || !buses.length || buses.length>limits.outputs ||
      !Array.isArray(edges) || edges.length!==inputs.length*buses.length ||
      !inputs.every((row,i)=>slotOk(row) && row.id==='in'+(i+1) && typeof row.solo==='boolean' &&
        Number.isFinite(row.pan) && Math.abs(row.pan)<=100) ||
      !buses.every(row=>slotOk(row) && row.id==='bus.'+row.code) ||
      new Set(buses.map(row=>row.id)).size!==buses.length) return false;
  // plan.sends is input-major. Reject malformed or reordered cells before
  // attaching either channel of a multiplier to an input.
  for (const [k,edge] of edges.entries()) {
    const input=inputs[Math.floor(k/buses.length)], bus=buses[k%buses.length];
    if (!gainOk(edge) || typeof edge.enabled!=='boolean' || edge.id!==input.id+':'+bus.code ||
        edge.sourceNode!==input.id || edge.destinationNode!==bus.id) return false;
  }
  return true;
}

export function listenerIsolation(input,i,policy) {
  if (!policy) return /^[al]:/.test(input.target)?'listenerWhole':'listenerUnknown';
  const excluded=policy.excluded & (1<<i);
  return i===3 ? (excluded?'listenerReturn':'listenerRisk') : (excluded?'listenerSelf':'listenerKeep');
}

export function listenerRoutes(mix,busId) {
  if (!validListenerMatrix(mix)) return null;
  const {inputs,buses}=mix;
  const j=buses.findIndex(bus=>bus.id===busId);
  if (j<0) return null;
  const policy=listenerPolicy(mix,j+1);
  if (mix.rehearsal && !policy) return null;
  let sends;
  try { sends=plan(mix).sends; } catch { return null; }
  const paths=trace(mix);
  const rows=inputs.map((input,i)=>{
    const k=i*buses.length+j;
    const {enabled,gain,reason}=paths[k];
    const isolation=listenerIsolation(input,i,policy);
    return {id:input.id,send:enabled?gain:null,reason,levels:sends[k],isolation};
  });
  return {trial:Boolean(policy),rows};
}

// A sum below -60 dB need not be a closed fader. Only a zero multiplier is off.
const level=value=>value===0?'−∞':(20*Math.log10(value)).toFixed(1).replace('-','−');

export const matrixLabel=({reason,levels},t)=>reason==='open'?levels.map(level).join(' / ')+' dB':t(reason);

export function routeWarning({mix,unavailable,switching},state,i,bus) {
  const fault=item=>unavailable?.has(item.id)?'pathLost':switching===item.id?'pathChanging':'';
  return fault(bus) || fault(mix.inputs[i]) || (state.apps?.[i]?.waiting && 'appPaused') ||
    (state.hold?.slot===i+1 && state.hold.closed && state.hold.label);
}

export function listenerTable(model,state,busId) {
  const {mix,t}=model;
  const result=listenerRoutes(mix,busId);
  if (!result) return `<p class="blocked" role="status">${t('listenerInvalid')}</p>`;
  const bus=mix.buses.find(row=>row.id===busId);
  const note=result.trial?'listenerTrial':'listenerUnverified';
  const rows=result.rows.map(({id,send,reason,levels,isolation},i)=>{
    const input=mix.inputs[i];
    const warning=routeWarning(model,state,i,bus);
    const matrix=matrixLabel({reason,levels},t);
    return `<tr data-listener-input="${id}">
      <th scope="row"><small>${esc(tag(input))}</small> <bdi>${name(input,t)}</bdi>
        ${mix.probe?'':`<small dir="auto">${secondaryLabel(input,t)}</small>`}</th>
      <td>${send===null?'—':db(send)+' dB'}</td>
      <td class="${reason==='open'?'':'blocked'}">${matrix}${warning?`<small class="blocked">${t(warning)}</small>`:''}</td>
      <td class="${isolation==='listenerKeep'?'':'blocked'}">${t(isolation)}</td></tr>`;
  }).join('');
  return `${mix.probe?'':`<strong>${t('pathOutput')} · <bdi>${secondaryLabel(bus,t)}</bdi></strong>`}
    <p>${t('listenerNote')}</p>
    ${state.error==='missingDevice'?`<p class="blocked">${t('missingDevice')}</p>`:''}
    <table class="listener-table" aria-label="${t('byListener')} · ${esc(bus.code)}">
    <thead><tr>${['input','pathSend','listenerMatrix','listenerCheck'].map(k=>`<th scope="col">${t(k)}</th>`).join('')}</tr></thead>
    <tbody>${rows}</tbody></table><p>${t(note)}</p>`;
}
