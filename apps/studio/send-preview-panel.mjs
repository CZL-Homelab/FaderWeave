// SPDX-License-Identifier: AGPL-3.0-only
import { esc, name, tag } from '../console/ui.mjs';
import { matrixLabel, routeWarning } from './listener-routes.mjs';
import { returnRisk } from './interview.mjs';
import { sendPreview } from './send-preview.mjs';

export const previewMessages={
  sendPreview:['预演发送','Preview sends'],
  previewHint:['勾选输出可在副本中反转发送，未勾选的保持原样。切换输入或离开即清空，现场不变。',
    'Check an output to reverse its send in a copy. Unchecked sends stay as they are. Changing input or leaving clears the preview. Live routes stay unchanged.'],
  previewReset:['重置预演','Reset preview'],
  previewFlip:['反转','Reverse'],
  previewCurrent:['当前','Current'],
  previewResult:['预演后','Proposed'],
  previewAdd:['新增发送','Sends added'],
  previewRemove:['移除发送','Sends removed'],
  previewRisk:['可能回送给本人','Possible self-return'],
  previewMask:['回送警告按采访演练的固定通道判断。嘉宾 A/B 中的排除规则不会改变此矩阵。','Return warnings use the fixed Interview channels. Guest A/B exclusions do not change this matrix.']
};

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
      <thead><tr>${['listenerBus','previewFlip','previewCurrent','previewResult'].map(key=>
        `<th scope="col" id="${key}">${t(key)}</th>`).join('')}</tr></thead>
      <tbody>${mix.buses.map((bus,j)=>`<tr data-preview-output="${esc(bus.id)}">
        <th scope="row">${esc(bus.code)} · <bdi>${name(bus,t)}</bdi><small id="preview-warning-${j}"></small></th>
        <td><input type="checkbox" data-preview-flip="${esc(bus.id)}" aria-label="${t('previewFlip')} · ${esc(bus.code)} · ${name(bus,t)}"
          aria-describedby="preview-hint preview-warning-${j} previewCurrent preview-before-${j} previewResult preview-after-${j}"></td>
        <td id="preview-before-${j}"></td><td id="preview-after-${j}"></td></tr>`).join('')}</tbody>
    </table><p>${t('listenerNote')}</p>
    <p>${t(first.trial?'previewMask':'listenerUnverified')}</p>`;
  const picker=page.querySelector('[data-preview-input]');
  const flips=[...page.querySelectorAll('[data-preview-flip]')];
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
    const selected=new Set();
    for (const [j,box] of flips.entries()) {
      box.disabled=Boolean(lost() || fault(mix.inputs[i]) || fault(mix.buses[j]));
      if (box.disabled) box.checked=false;
      if (box.checked) selected.add(mix.buses[j].id);
    }
    const result=initial ?? sendPreview(mix,picker.value,selected);
    if (!result) return reject();
    let added=0,removed=0;
    for (const [j,{before,after}] of result.rows.entries()) {
      const cells=flips[j].closest('tr').cells;
      const warning=lost()?'missingDevice':routeWarning(model,state,i,mix.buses[j]);
      const risk=result.trial && after.enabled && returnRisk(mix.edges[i*mix.buses.length+j].id);
      cells[0].querySelector('small').textContent=warning?t(warning):'';
      cells[0].classList.toggle('blocked',Boolean(warning));
      for (const [k,path] of [before,after].entries()) {
        const cell=cells[k+2];
        cell.textContent=matrixLabel(path,t);
        cell.classList.toggle('blocked',path.reason!=='open' || (k===1 && risk));
      }
      if (risk) cells[3].append(' · '+t('previewRisk'));
      if (after.enabled && !before.enabled) added++;
      if (before.enabled && !after.enabled) removed++;
    }
    const summary=`${t('previewAdd')} ${added} · ${t('previewRemove')} ${removed}`;
    if (count.textContent!==summary) count.textContent=summary;
  }
  function reset() {
    for (const box of flips) box.checked=false;
    refresh();
  }
  page.addEventListener('change',event=>{
    const {target}=event;
    if (target!==picker && !flips.includes(target)) return;
    // A preview change must never finish a pending fader edit in the document.
    event.stopPropagation();
    if (target===picker) reset();
    else refresh();
  });
  refresh(first);
  return {refresh,reset};
}
