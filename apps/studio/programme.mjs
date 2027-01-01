// SPDX-License-Identifier: AGPL-3.0-only
// Desktop only. No route edits, scene state, remote commands or raw samples.
import { auditionPanel } from './audition.mjs';
import { micSharingTrial, sharingTable } from './mic-sharing.mjs';
const copy = {
  zh: {
    title:'A2 节目总线', sharing:'双麦增益共享', start:'测量响度', end:'关闭计量', reset:'复位', compare:'子混音 · 同响度 A/B',
    note:'限幅后 · 峰值自复位起保持', gap:'计量不完整，请复位', stale:'读数中断，等待更新',
    wait:'等待采样', gate:'未过门限', seconds:'秒',
    labels:['采样峰值','真峰值估计','瞬时 · 400 ms','短时 · 3 s','综合']
  },
  en: {
    title:'A2 Programme', sharing:'Dual-mic gain sharing', start:'Measure loudness', end:'Close meter', reset:'Reset', compare:'Submix · Compare A/B',
    note:'Post-limiter · peaks held since reset', gap:'Incomplete. Reset the meter.', stale:'Readings interrupted',
    wait:'Waiting for samples', gate:'Gated', seconds:'s',
    labels:['Sample peak','True peak est.','Momentary · 400 ms','Short-term · 3 s','Integrated']
  }
};
const fields = ['sample','truePeak','momentary','shortTerm','integrated'];
const units = ['dBFS','dBTP','LUFS','LUFS','LUFS'];
const minimum = [1,1,4,30,4];

export function programmeMeter({model,state,post,flush}) {
  const root = document.createElement('section');
  root.className = 'programme-meter';
  const eligible = ()=>model.mix?.rehearsal && model.mix.probe && !model.live &&
    model.inUse && state.phase === 'running';
  const audition = auditionPanel({model,state,post,flush,eligible,anchor:root});
  let sharing;
  let enabled = false, epoch = 0, lastTick = 0, deadline = 0, frame, stale = false, layout;
  const label = (node,value)=>{ if (node.textContent !== value) node.textContent = value; };

  function paint() {
    if (!enabled || !root.isConnected || document.hidden) return;
    const t = copy[model.lang];
    const status = frame?.incomplete ? t.gap : stale ? t.stale : !frame ? t.wait :
      (frame.ticks / 10).toFixed(1) + ' ' + t.seconds;
    label(root.querySelector('[data-elapsed]'),status);
    root.classList.toggle('invalid', Boolean(frame?.incomplete || stale));
    root.classList.toggle('over', Number.isFinite(frame?.truePeak) && frame.truePeak >= 0);
    for (const [i,key] of fields.entries()) {
      const value = frame?.[key];
      const text = !frame || frame.incomplete || frame.ticks < minimum[i] ? '—' :
        value === null ? (key === 'integrated' ? t.gate : '−∞') : (value>0 ? '+' : '')+value.toFixed(1);
      label(root.querySelector('[data-reading="'+key+'"]'),text);
    }
  }

  function sync() {
    if (!eligible()) {
      audition.clear();
      sharing=null;
      if (root.isConnected) {
        root.remove();
        root.replaceChildren();
      }
      enabled = stale = false;
      epoch = lastTick = 0;
      frame = layout = null;
      return;
    }
    const next = model.lang + enabled;
    if (next === layout) return;
    const t = copy[model.lang];
    layout = next;
    root.setAttribute('aria-label',t.title);
    root.innerHTML = `<div><strong>${t.title}</strong>${enabled ?
      `<span data-elapsed></span><small>${t.note}</small>` : ''}</div>
      ${enabled ? `<dl>${fields.map((key,i)=>`<div><dt>${t.labels[i]}</dt>
        <dd><b data-reading="${key}">—</b> ${units[i]}</dd></div>`).join('')}</dl>` : ''}
      <div class="programme-actions">
        <button data-action="mic-sharing" aria-expanded="${Boolean(sharing)}">${t.sharing}</button>
        <button data-action="audition-open" aria-expanded="false">${t.compare}</button>
        ${enabled ? `<button data-action="programme-reset">${t.reset}</button>` : ''}
        <button data-action="programme-toggle" aria-pressed="${enabled}">${enabled?t.end:t.start}</button>
      </div>${sharing?sharingTable(sharing,model.lang):''}`;
    if (!root.isConnected) document.getElementById('alerts').after(root);
    audition.sync();
    paint();
  }

  function share() {
    if (!eligible() || !root.isConnected || document.hidden) return;
    sharing=sharing?null:micSharingTrial();
    root.querySelector('[data-action="mic-sharing"]').setAttribute('aria-expanded',String(Boolean(sharing)));
    if (sharing) root.insertAdjacentHTML('beforeend',sharingTable(sharing,model.lang));
    else root.querySelector('[data-mic-sharing]').remove();
  }

  function command(toggle) {
    if (!eligible() || (!toggle && !enabled)) return;
    if (toggle) enabled = !enabled;
    frame = null;
    lastTick = 0;
    stale = false;
    deadline = performance.now() + 1200;
    post({action:'programme',run:state.run,epoch:++epoch,enabled});
    if (toggle) {
      sync();
      root.querySelector('[data-action="programme-toggle"]').focus({preventScroll:true});
    } else paint();
  }

  function receive(data) {
    if (!enabled || !eligible() || (document.hidden && !data.incomplete) ||
        data.run !== state.run || data.epoch !== epoch ||
        frame?.incomplete || typeof data.incomplete !== 'boolean' ||
        !Number.isSafeInteger(data.ticks) || data.ticks < 0 ||
        (!data.incomplete && data.ticks <= lastTick) ||
        !fields.every(key=>data[key] === null || Number.isFinite(data[key]))) return;
    frame = data;
    lastTick = data.ticks;
    deadline = performance.now() + 1200;
    stale = false;
    paint();
  }
  function expire() {
    if (!enabled || stale || frame?.incomplete) return;
    frame = null;
    stale = true;
    paint();
  }
  document.addEventListener('visibilitychange',()=>{
    if (document.hidden) expire();
    else paint();
  });
  // Reuse the Studio meter pulse and its watchdog. No extra polling timer.
  function check() {
    if (enabled && !stale && performance.now() >= deadline) expire();
  }
  return {sync,share,command,receive,expire,check,audition};
}
