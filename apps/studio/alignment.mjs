// SPDX-License-Identifier: AGPL-3.0-only
import { esc, name, tag } from '../console/ui.mjs';

const maxMs=250;
export const alignmentMessages = {
  alignTitle:['输出对齐','Output timing'], alignAdd:['应用延迟','Apply delay'], alignZero:['归零','Reset to zero'],
  alignNote:['只延迟较早到达的一侧。例如耳机早 17 ms，就给耳机加 17 ms，较晚的输出保持 0。','Delay only the earlier side. If headphones lead by 17 ms, add 17 ms to headphones and leave the later output at 0.'],
  alignInfo:['手动补偿，未测量硬件延迟。整路延后，无回声。调整会重新填充缓存，也影响该总线的录音。停止后归零。','Manual offset. No hardware measurement. Delays the whole output without echo. Changes refill its buffer and affect any bus recording. Resets on stop.'],
  alignCurrent:['已设延迟','Configured delay'], alignInvalid:['请输入 0–250 的整数毫秒数。','Enter whole milliseconds from 0 to 250.'],
  alignReady:['开始混音或内存测试后可调。','Start a mix or silent test to adjust.']
};

export function mountAlignment({model,state,panel,sendMix}) {
  function open() {
    const {t,mix}=model;
    const rows=mix.buses.map((bus,j)=>{
      if (!bus.target || state.phase!=='running') return '';
      const ms=state.alignment?.[j] ?? 0;
      return `<section class="align-row"><h3>${tag(bus)} · ${name(bus,t)}</h3>
        <small>${esc(bus.src)}</small>
        <div class="signal-actions">
          <label>${tag(bus)} <input type="number" min="0" max="${maxMs}" required step="1" value="${ms}" data-offset="${j}"> ms</label>
          <button data-action="align-set" data-id="${j}">${t('alignAdd')}</button>
          <button data-action="align-zero" data-id="${j}">${t('alignZero')}</button>
        </div><output data-delay="${j}" role="status">${t('alignCurrent')} · ${ms} ms</output></section>`;
    }).join('');
    panel.querySelector('.signal-page').innerHTML=`<p>${t('alignNote')}</p>
      ${rows || '<p>'+t('alignReady')+'</p>'}<p>${t('alignInfo')}</p>`;
  }
  function handle(key,id) {
    if (!['align-set','align-zero'].includes(key) || state.phase!=='running' || !model.mix.buses[id]?.target) return false;
    const field=panel.querySelector('[data-offset="'+id+'"]');
    const ms=key==='align-zero'?0:field.valueAsNumber;
    const error=panel.querySelector('#form-error');
    error.hidden=Number.isInteger(ms) && ms>=0 && ms<=maxMs;
    if (!error.hidden) {
      error.textContent=model.t('alignInvalid');
      field.focus();
      return true;
    }
    state.alignment ??= model.mix.buses.map(()=>0);
    state.alignment[id]=ms;
    sendMix();
    field.value=ms;
    panel.querySelector('[data-delay="'+id+'"]').textContent=model.t('alignCurrent')+' · '+ms+' ms';
    return true;
  }
  return {open,handle};
}
