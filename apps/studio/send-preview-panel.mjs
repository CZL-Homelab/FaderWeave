// SPDX-License-Identifier: AGPL-3.0-only
import { esc, name, tag } from '../console/ui.mjs';
import { matrixLabel, routeWarning } from './listener-routes.mjs';
import { returnRisk } from './interview.mjs';
import { sendImpact, sendPreview } from './send-preview.mjs';

export const previewMessages={
  sendPreview:['预演发送','Preview sends'],
  previewHint:['勾选可反转发送。填入发送增益可单独试调，留空跟随当前值。切换输入或离开即清空，现场不变。',
    'Check to reverse a send. Enter a send gain or leave it blank to follow the current value. Changing input or leaving clears the preview. Live routes stay unchanged.'],
  previewGain:['预演发送增益（dB）','Proposed send gain (dB)'],
  previewOpens:['矩阵接通','Matrix opens'],
  previewCloses:['矩阵关断','Matrix closes'],
  previewBlocked:['矩阵仍阻断','Matrix still blocked'],
  previewDelta:['左右变化','L/R change'],
  previewGainCount:['增益变化','Gains changed'],
  previewEdits:['反转 / 发送 dB','Reverse / send dB'],
  previewInvalid:['发送增益须为 −60 到 +12 dB，或清空跟随当前值。','Use −60 to +12 dB or clear the field to follow the current gain.'],
  previewReset:['重置预演','Reset preview'],
  previewFlip:['反转','Reverse'],
  previewCurrent:['当前','Current'],
  previewResult:['预演后','Proposed'],
  previewAdd:['新增发送','Sends added'],
  previewRemove:['移除发送','Sends removed'],
  previewRisk:['可能回送给本人','Possible self-return'],
  previewMask:['回送警告按采访演练的固定通道判断。嘉宾 A/B 中的排除规则不会改变此矩阵。','Return warnings use the fixed Interview channels. Guest A/B exclusions do not change this matrix.']
};

function impactText(row,t) {
  const {change,delta}=sendImpact(row);
  if (change==='opened') return t('previewOpens');
  if (change==='closed') return t('previewCloses');
  if (change==='blocked') return t('previewBlocked');
  if (change==='same') return '';
  const signed=value=>value===null?'—':Math.abs(value)<.05?'0.0':
    (value>0?'+':'−')+Math.abs(value).toFixed(1);
  return t('previewDelta')+' '+delta.map(signed).join(' / ')+' dB';
}

// Preview choices belong to this one open page. No host, history or scene actions.
export function previewPage(model,state,page,sourceId) {
  const {mix,t}=model;
  const slots=[...mix.inputs,...mix.buses];
  const targets=slots.map(slot=>slot.target);
  const run=state.run;
  const inputId=sourceId ?? (mix.inputs.find(item=>item.id===model.selected) || mix.inputs[0]).id;
  const reject=()=>{ page.innerHTML=`<p class="blocked" role="status">${t('listenerInvalid')}</p>`; };
  const first=sendPreview(mix,inputId);
  if (!first) return reject();
  page.innerHTML=`<div class="signal-fields"><label>${t('input')}
    <select data-preview-input>${mix.inputs.map(input=>
      `<option value="${esc(input.id)}" ${inputId===input.id?'selected':''}>${esc(tag(input))} · ${name(input,t)}</option>`).join('')}</select>
    </label></div><p id="preview-hint">${t('previewHint')}</p>
    <div class="signal-actions"><button type="button" data-action="preview-reset">${t('previewReset')}</button>
      <span role="status" data-preview-count></span></div>
    <table class="listener-table send-preview" aria-label="${t('sendPreview')}">
      <thead><tr>${['listenerBus','previewEdits','previewCurrent','previewResult'].map(key=>
        `<th scope="col" id="${key}">${t(key)}</th>`).join('')}</tr></thead>
      <tbody>${mix.buses.map((bus,j)=>`<tr data-preview-output="${esc(bus.id)}">
        <th scope="row">${esc(bus.code)} · <bdi>${name(bus,t)}</bdi><small id="preview-warning-${j}"></small>
          <small id="preview-impact-${j}" data-preview-impact="${esc(bus.id)}"></small></th>
        <td><input type="checkbox" data-preview-flip="${esc(bus.id)}" aria-label="${t('previewFlip')} · ${esc(bus.code)} · ${name(bus,t)}"
          aria-describedby="preview-hint preview-warning-${j} preview-impact-${j} previewCurrent preview-before-${j} previewResult preview-after-${j}">
          <input type="number" min="-60" max="12" step="any" data-preview-gain="${esc(bus.id)}"
            aria-label="${t('previewGain')} · ${esc(bus.code)} · ${name(bus,t)}"
            aria-describedby="preview-hint preview-warning-${j} preview-impact-${j} preview-after-${j}"></td>
        <td id="preview-before-${j}"></td><td id="preview-after-${j}"></td></tr>`).join('')}</tbody>
    </table><p>${t('listenerNote')}</p>
    <p>${t(first.trial?'previewMask':'listenerUnverified')}</p>`;
  const picker=page.querySelector('[data-preview-input]');
  const flips=[...page.querySelectorAll('[data-preview-flip]')];
  const fields=[...page.querySelectorAll('[data-preview-gain]')];
  const count=page.querySelector('[data-preview-count]');
  const fault=slot=>model.unavailable?.has(slot.id) || model.switching===slot.id;
  const lost=()=>state.error==='missingDevice';
  function refresh(initial) {
    if (!page.isConnected || document.hidden || !page.contains(picker)) return;
    if (model.live || model.mix!==mix || run!==state.run) return reject();
    const i=mix.inputs.findIndex(input=>input.id===picker.value);
    // Rebinding can change a target in place. Never transfer a proposal to it.
    const current=[...mix.inputs,...mix.buses];
    if (i<0 || current.length!==slots.length ||
        current.some((slot,k)=>slot!==slots[k] || slot.target!==targets[k])) return reject();
    const selected=new Set(), gains=new Map();
    let invalid=false,adjusted=0;
    for (const [j,box] of flips.entries()) {
      box.disabled=Boolean(lost() || fault(mix.inputs[i]) || fault(mix.buses[j]));
      const field=fields[j], id=mix.buses[j].id;
      const edge=mix.edges?.[i*mix.buses.length+j];
      if (!edge || edge.sourceNode!==picker.value || edge.destinationNode!==id) return reject();
      const currentGain=edge.gain;
      field.placeholder=String(currentGain);
      field.disabled=box.disabled;
      if (box.disabled) {
        box.checked=false;
        field.value='';
      }
      if (box.checked) selected.add(id);
      field.setAttribute('aria-invalid',String(!field.validity.valid));
      if (!field.validity.valid) invalid=true;
      else if (field.value!=='') {
        gains.set(id,field.valueAsNumber);
        if (field.valueAsNumber!==currentGain) adjusted++;
      }
    }
    // Keep the current column fresh, but never display a partial proposal.
    const result=initial ?? (invalid?sendPreview(mix,picker.value):sendPreview(mix,picker.value,selected,gains));
    if (!result) return reject();
    let added=0,removed=0;
    for (const [j,{before,after}] of result.rows.entries()) {
      const cells=flips[j].closest('tr').cells;
      const warning=lost()?'missingDevice':routeWarning(model,state,i,mix.buses[j]);
      const risk=result.trial && after.enabled && returnRisk(mix.edges[i*mix.buses.length+j].id);
      const edited=flips[j].checked || (fields[j].value!=='' &&
        fields[j].valueAsNumber!==mix.edges[i*mix.buses.length+j].gain);
      cells[0].querySelector('[data-preview-impact]').textContent=edited && !invalid?impactText(result.rows[j],t):'';
      cells[0].querySelector('#preview-warning-'+j).textContent=warning?t(warning):'';
      cells[0].classList.toggle('blocked',Boolean(warning));
      for (const [k,path] of [before,after].entries()) {
        const cell=cells[k+2];
        if (k===1 && invalid) {
          cell.textContent='—';
          cell.classList.add('blocked');
          continue;
        }
        cell.textContent=matrixLabel(path,t);
        cell.classList.toggle('blocked',path.reason!=='open' || (k===1 && risk));
      }
      if (risk && !invalid) cells[3].append(' · '+t('previewRisk'));
      if (after.enabled && !before.enabled) added++;
      if (before.enabled && !after.enabled) removed++;
    }
    const summary=invalid?t('previewInvalid'):
      `${t('previewAdd')} ${added} · ${t('previewRemove')} ${removed} · ${t('previewGainCount')} ${adjusted}`;
    count.classList.toggle('blocked',invalid);
    if (count.textContent!==summary) count.textContent=summary;
  }
  function reset() {
    for (const box of flips) box.checked=false;
    for (const field of fields) field.value='';
    refresh();
  }
  page.addEventListener('input',event=>{
    if (fields.includes(event.target)) refresh();
  });
  page.addEventListener('change',event=>{
    const {target}=event;
    if (target!==picker && !flips.includes(target) && !fields.includes(target)) return;
    // A preview change must never finish a pending fader edit in the document.
    event.stopPropagation();
    if (target===picker) reset();
    else if (flips.includes(target)) refresh();
  });
  refresh(first);
  return {refresh,reset};
}
