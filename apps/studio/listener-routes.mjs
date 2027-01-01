// SPDX-License-Identifier: AGPL-3.0-only
import { visitRoutes } from '../../packages/routes/mix.mjs';
import { limits, plan, studioMix } from '../../packages/routes/studio.mjs';
import { db, esc, name, secondaryLabel, tag } from '../console/ui.mjs';
import { listenerPolicy } from './interview.mjs';

export const listenerMessages={
  byListener:['按听众','By listener'],
  listenerCompare:['对比输出','Compare with'],
  listenerSingle:['仅看单路','Single output'],
  listenerDiff:['仅看差异和警告','Differences and warnings only'],
  listenerChanged:['配置差异','Routing differences'],
  listenerWarnings:['有警告','With warnings'],
  listenerMatch:['两路矩阵配置相同，当前无警告。','The two matrix paths match with no current warnings.'],
  listenerChange:['有差异','Different'],
  listenerAll:['全部听众','All listeners'],
  listenerAllChanged:['全部听众差异','Differing across listeners'],
  listenerExclusionOnly:['仅隔离差异','Exclusion only'],
  listenerAllMatch:['所有输出的矩阵配置相同，当前无警告。','All outputs match with no current warnings.'],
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
function validListenerMatrix(mix) {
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

// Check the layout too. Swapping whole columns can leave every edge consistent
// with its new neighbours while changing the meaning of an output slot.
function matchesLayout({inputs,buses,probe,layout}) {
  const expected=studioMix(inputs.length,buses.length,probe,layout);
  const matches=(row,slot)=>row.kind===slot.kind && row.id===slot.id &&
    (!probe || !row.target || row.target===slot.target);
  return expected.inputs.every((slot,i)=>matches(inputs[i],slot)) &&
    expected.buses.every((slot,j)=>matches(buses[j],slot) && buses[j].code===slot.code);
}

// plan validates every rack, even on disconnected sends. Reject a stale
// derived gate instead of previewing a dry path through a silent insert.
function gatesMatch({buses,edges},racks=[]) {
  const closed=new Set();
  for (const [i,j,ops] of racks) {
    if (ops[0][0]==='silence') closed.add(i<0?buses[j]:edges[i*buses.length+j]);
  }
  return [...buses,...edges].every(item=>Boolean(item.rackClosed)===closed.has(item));
}

// Both inspections need the same validated matrix, including currently
// disconnected racks. Visit only route fields, never arbitrary edge metadata.
export function previewMatrix(mix) {
  try {
    if (typeof mix?.probe!=='boolean' ||
        (mix.rehearsal!==undefined && typeof mix.rehearsal!=='boolean') ||
        !validListenerMatrix(mix) || !matchesLayout(mix)) return null;
    const {inputs,buses,edges,racks:graphs}=mix;
    const policies=mix.rehearsal ? buses.map((_,j)=>listenerPolicy(mix,j+1)) : null;
    if (policies?.includes(null)) return null;
    if (graphs!==undefined && (!graphs || ![null,Object.prototype].includes(Object.getPrototypeOf(graphs)))) return null;
    const {sends,racks}=plan({inputs,buses,edges,racks:graphs});
    if (!gatesMatch(mix,racks)) return null;
    const reasons=[];
    visitRoutes(mix,(_edge,_input,_bus,reason)=>reasons.push(reason));
    return {sends,reasons,policies};
  } catch {
    return null;
  }
}

function column(mix,busId,matrix) {
  if (!matrix) return null;
  const {inputs,buses,edges}=mix;
  const j=buses.findIndex(bus=>bus.id===busId);
  if (j<0) return null;
  const policy=matrix.policies?.[j];
  const rows=inputs.map((input,i)=>{
    const k=i*buses.length+j;
    const {enabled,gain}=edges[k];
    const isolation=listenerIsolation(input,i,policy);
    return {id:input.id,send:enabled?gain:null,reason:matrix.reasons[k],levels:matrix.sends[k],isolation};
  });
  return {trial:Boolean(policy),rows};
}

export function listenerRoutes(mix,busId) {
  return column(mix,busId,previewMatrix(mix));
}

export function compareListeners(mix,leftId,rightId) {
  if (leftId===rightId) return null;
  // Both columns must use the same validated projection, even with shared taps.
  const matrix=previewMatrix(mix);
  const a=column(mix,leftId,matrix), b=column(mix,rightId,matrix);
  if (!a || !b) return null;
  const rows=a.rows.map((left,i)=>{
    const right=b.rows[i];
    const changed=left.send!==right.send || left.reason!==right.reason ||
      left.isolation!==right.isolation || left.levels.some((v,k)=>v!==right.levels[k]);
    return {id:left.id,left,right,changed};
  });
  return {trial:a.trial,rows};
}

// A row differs when any projected field differs; it differs only by
// exclusion when send, reason and levels all match and only isolation moves.
const sameRoute=(a,b)=>a.send===b.send && a.reason===b.reason && a.isolation===b.isolation &&
  a.levels.every((v,k)=>v===b.levels[k]);
const sameExceptIsolation=(a,b)=>a.send===b.send && a.reason===b.reason &&
  a.levels.every((v,k)=>v===b.levels[k]);

// Every listener against every other, from one validated projection. This
// answers what the pairwise view cannot: which inputs vary at all, which
// pairs differ only by self/OBS exclusion, and who excludes what.
export function compareAllListeners(mix) {
  if (!mix || !Array.isArray(mix.buses) || mix.buses.length<2) return null;
  const matrix=previewMatrix(mix);
  if (!matrix) return null;
  const columns=mix.buses.map(bus=>{
    const col=column(mix,bus.id,matrix);
    return col?{id:bus.id,...col}:null;
  });
  if (columns.some(col=>!col)) return null;
  const rows=mix.inputs.map((input,i)=>{
    const cells=columns.map(col=>col.rows[i]);
    const varied=cells.some(cell=>!sameRoute(cell,cells[0]));
    return {id:input.id,cells,varied,exclusionOnly:varied && cells.every(cell=>sameExceptIsolation(cell,cells[0]))};
  });
  const pairs=[];
  for (let a=0;a<columns.length;a++) for (let b=a+1;b<columns.length;b++) {
    const differing=rows.filter(row=>!sameRoute(row.cells[a],row.cells[b]));
    pairs.push({left:columns[a].id,right:columns[b].id,leftIndex:a,rightIndex:b,
      differences:differing.length,exclusionOnly:differing.length>0 &&
        differing.every(row=>sameExceptIsolation(row.cells[a],row.cells[b]))});
  }
  const exclusions=columns.map(({id,rows:colRows})=>({id,
    excluded:colRows.filter(row=>row.isolation==='listenerSelf' || row.isolation==='listenerReturn').map(row=>row.id),
    risks:colRows.filter(row=>row.isolation==='listenerRisk').map(row=>row.id)}));
  return {trial:columns[0].trial,columns,rows,pairs,exclusions};
}

// A sum below -60 dB need not be a closed fader. Only a zero multiplier is off.
const level=value=>value===0?'−∞':(20*Math.log10(value)).toFixed(1).replace('-','−');

export const matrixLabel=({reason,levels},t)=>reason==='open'?levels.map(level).join(' / ')+' dB':t(reason);

export function routeWarning({mix,unavailable,switching},state,i,bus) {
  const fault=item=>unavailable?.has(item.id)?'pathLost':switching===item.id?'pathChanging':'';
  return fault(bus) || fault(mix.inputs[i]) || (state.apps?.[i]?.waiting && 'appPaused') ||
    (state.hold?.slot===i+1 && state.hold.closed && state.hold.label);
}

function previewButton(input,t) {
  return `<button type="button" data-action="listener-preview" data-listener-preview data-id="${esc(input.id)}"
    aria-label="${t('sendPreview')} · ${esc(tag(input))} · ${name(input,t)}">${t('sendPreview')}</button>`;
}

export function listenerComparison(model,state,leftId,rightId,filter) {
  const {mix,t}=model, result=compareListeners(mix,leftId,rightId);
  if (!result) return {summary:t('listenerInvalid'),html:''};
  const pair=[leftId,rightId].map(id=>mix.buses.find(bus=>bus.id===id));
  const header=pair.map(bus=>`<th scope="col">${esc(bus.code)} · <bdi>${name(bus,t)}</bdi>
    ${mix.probe?'':`<small dir="auto">${secondaryLabel(bus,t)}</small>`}</th>`).join('');
  const missing=state.error==='missingDevice';
  let differences=0, warnings=0;
  const rows=result.rows.map(({id,left,right,changed},i)=>{
    const alerts=pair.map(bus=>routeWarning(model,state,i,bus));
    const warn=missing || alerts.some(Boolean) || left.isolation==='listenerRisk' || right.isolation==='listenerRisk';
    if (changed) differences++;
    if (warn) warnings++;
    if (filter && !changed && !warn) return '';
    const input=mix.inputs[i];
    const cells=[left,right].map((route,j)=>`<td>
      <small>${t('pathSend')} · ${route.send===null?'—':db(route.send)+' dB'}</small>
      <span class="${route.reason==='open'?'':'blocked'}">${matrixLabel(route,t)}</span>
      <small class="${route.isolation==='listenerRisk'?'blocked':''}">${t(route.isolation)}</small>
      ${alerts[j]?`<small class="blocked">${t(alerts[j])}</small>`:''}</td>`).join('');
    return `<tr data-listener-pair="${id}"><th scope="row"><small>${esc(tag(input))}</small>
      <bdi>${name(input,t)}</bdi>${changed?`<small class="difference">${t('listenerChange')}</small>`:''}
      ${previewButton(input,t)}</th>${cells}</tr>`;
  }).join('');
  const summary=`${t('listenerChanged')} ${differences} / ${result.rows.length} · ${t('listenerWarnings')} ${warnings}`;
  const html=`<p>${t('listenerNote')}</p>${missing?`<p class="blocked">${t('missingDevice')}</p>`:''}
    <table class="listener-table listener-pair" aria-label="${t('byListener')}">
    <thead><tr><th scope="col">${t('input')}</th>${header}</tr></thead>
    <tbody>${rows || `<tr><td colspan="3">${t('listenerMatch')}</td></tr>`}</tbody></table><p>${t(result.trial?'listenerTrial':'listenerUnverified')}</p>`;
  return {summary,html};
}

export function listenerAllComparison(model,state,filter) {
  const {mix,t}=model, result=compareAllListeners(mix);
  if (!result) return {summary:t('listenerInvalid'),html:''};
  const header=mix.buses.map(bus=>`<th scope="col">${esc(bus.code)} · <bdi>${name(bus,t)}</bdi>
    ${mix.probe?'':`<small dir="auto">${secondaryLabel(bus,t)}</small>`}</th>`).join('');
  const pairs=result.pairs.map(pair=>{
    const left=mix.buses[pair.leftIndex], right=mix.buses[pair.rightIndex];
    return `<li data-listener-all-pair="${esc(pair.left)}:${esc(pair.right)}">${esc(left.code)} vs ${esc(right.code)} · ${pair.differences} ${t('listenerChanged')}${pair.exclusionOnly?` · ${t('listenerExclusionOnly')}`:''}</li>`;
  }).join('');
  const missing=state.error==='missingDevice';
  let varied=0, warnings=0;
  const rows=result.rows.map(({id,cells,varied:rowVaried,exclusionOnly},i)=>{
    const alerts=mix.buses.map(bus=>routeWarning(model,state,i,bus));
    const warn=missing || alerts.some(Boolean) || cells.some(route=>route.isolation==='listenerRisk');
    if (rowVaried) varied++;
    if (warn) warnings++;
    if (filter && !rowVaried && !warn) return '';
    const input=mix.inputs[i];
    const cellHtml=cells.map((route,j)=>`<td>
      <small>${t('pathSend')} · ${route.send===null?'—':db(route.send)+' dB'}</small>
      <span class="${route.reason==='open'?'':'blocked'}">${matrixLabel(route,t)}</span>
      <small class="${route.isolation==='listenerRisk'?'blocked':''}">${t(route.isolation)}</small>
      ${alerts[j]?`<small class="blocked">${t(alerts[j])}</small>`:''}</td>`).join('');
    return `<tr data-listener-all="${id}"><th scope="row"><small>${esc(tag(input))}</small>
      <bdi>${name(input,t)}</bdi>${rowVaried?`<small class="difference">${t('listenerChange')}</small>`:''}${rowVaried && exclusionOnly?`<small class="difference">${t('listenerExclusionOnly')}</small>`:''}
      ${previewButton(input,t)}</th>${cellHtml}</tr>`;
  }).join('');
  const summary=`${t('listenerAllChanged')} ${varied} / ${result.rows.length} · ${t('listenerWarnings')} ${warnings}`;
  const html=`<p>${t('listenerNote')}</p>${missing?`<p class="blocked">${t('missingDevice')}</p>`:''}
    <ul class="listener-pairs">${pairs}</ul>
    <table class="listener-table listener-all" aria-label="${t('listenerAll')}">
    <thead><tr><th scope="col">${t('input')}</th>${header}</tr></thead>
    <tbody>${rows || `<tr><td colspan="${mix.buses.length+1}">${t('listenerAllMatch')}</td></tr>`}</tbody></table><p>${t(result.trial?'listenerTrial':'listenerUnverified')}</p>`;
  return {summary,html};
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
        ${mix.probe?'':`<small dir="auto">${secondaryLabel(input,t)}</small>`}
        ${previewButton(input,t)}</th>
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
