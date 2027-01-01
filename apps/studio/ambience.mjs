// SPDX-License-Identifier: AGPL-3.0-only
import { refreshNumericEntries } from '../console/numeric-entry.mjs';
const labels = {
  zh:{
    early:'短卷积 · 早期反射', fixed:'内置合成响应', points:'个反射点',
    room:'人声共享混响', echo:'双抽头回声', tap:'发送位置', post:'B 推子后', pre:'B 推子前',
    hint:'纯湿返回 · 仅当前听众 · 静音会清除共享尾音',
    before:'沿用 A 的发送电平。带发送效果的人声只支持推子后。',
    delayMs:'预延迟', decay:'衰减长度', off:'关', send:'发送',
    sameMs:'同向 · −9 dB', crossMs:'左右互换 · −15 dB', sameFeedback:'同向反馈', crossFeedback:'互换反馈',
    silent:'无湿声', peak:'总线前湿声采样峰值', cut:'已截断尾音'
  },
  en:{
    early:'Short IR · Early reflections', fixed:'Fixed synthetic IR', points:'reflections',
    room:'Shared voice reverb', echo:'Two-tap echo', tap:'Send position', post:'Post B fader', pre:'Pre B fader',
    hint:'Wet only · This listener only · Muting clears the shared tail',
    before:'Keeps the A send level. Voice inserts require post-fader.',
    delayMs:'Pre-delay', decay:'Decay', off:'Off', send:'Send',
    sameMs:'Same · −9 dB', crossMs:'Swap · −15 dB', sameFeedback:'Same feedback', crossFeedback:'Swap feedback',
    silent:'No wet signal', peak:'Wet sample peak before bus', cut:'Tail cleared'
  }
};

export const returns = ['room','echo','early'];
const fields = {room:['delayMs','decay'],echo:['sameMs','crossMs','sameFeedback','crossFeedback'],early:[]};
const ir = {hz:48000,frames:4096,taps:64};
const duration = (1000*ir.frames/ir.hz).toFixed(1)+' ms';
export const newEarly = ()=>({enabled:false,pre:false,sends:[-15,-15,-15]});
export const newRoom = ()=>({enabled:false,pre:false,sends:[-15,-15,-15],delayMs:20,decay:50});
export const newEcho = ()=>({enabled:false,pre:false,sends:[-12,-12,-12],
  sameMs:120,crossMs:210,sameFeedback:30,crossFeedback:15});

export function wetSettings(kind,draft,allowed) {
  const result = {pre:draft.pre,sends:draft.sends.map((db,i)=>allowed & (1<<i) ? db : -60)};
  for (const key of fields[kind]) result[key] = draft[key];
  return result;
}

export function validWet(kind,proof,settings) {
  if (!proof || proof.pre!==settings.pre || fields[kind].some(key=>proof[key]!==settings[key]) ||
      (kind==='early' && (proof.hz!==ir.hz || proof.frames!==ir.frames || proof.taps!==ir.taps)) ||
      !Array.isArray(proof.sends) || proof.sends.length!==3 || typeof proof.truncated!=='boolean' ||
      !(proof.peakDb===null || (Number.isFinite(proof.peakDb) && proof.peakDb<=97)) ||
      !Number.isInteger(proof.mask) || proof.mask<1 || proof.mask>7) return false;
  // A held mute can reduce the native set. It cannot reopen a closed send.
  return settings.sends.every((db,i)=>db===proof.sends[i] && (db>-60 || !(proof.mask & (1<<i))));
}

export function wetControls(model,kind) {
  const t = labels[model.lang];
  const slider = (key,min,max,title=t[key],unit=key.endsWith('Ms') ? 'ms' : '%',format='plain')=>`<label>
    <span>${title}</span><output></output>
    <input type="range" min="${min}" max="${max}" step="1" data-${kind}-level="${key}"
      data-numeric data-numeric-format="${format}"
      aria-label="${t[kind]} · ${title} · ${unit}"></label>`;
  const controls = kind==='early' ? `<div>${t.fixed}<b>${ir.hz/1000} kHz · 2 × 2</b></div>
    <div>${ir.taps} ${t.points}<b>${duration}</b></div>` :
    kind==='room' ? slider('delayMs',0,100)+slider('decay',0,80) :
    ['same','cross'].map(side=>`<div class="echo-pair">
      ${slider(side+'Ms',20,500)}${slider(side+'Feedback',0,45)}</div>`).join('');
  return `<div class="submix-guard">
    <label><input type="checkbox" data-${kind}> ${t[kind]}</label>
    <select data-${kind}-tap aria-label="${t[kind]} · ${t.tap}" disabled>
      <option value="post">${t.post}</option><option value="pre">${t.pre}</option>
    </select><small>${t.hint}</small>
    <div class="wet-levels ${kind}-levels" hidden>
      ${['hostMic','phoneMic','tabletMic'].map((key,i)=>slider(String(i),-60,0,model.t(key),t.send+' dB','db')).join('')}
      ${controls}
    </div><small data-${kind}-note hidden>${t.before}</small></div>`;
}

const isSend = key=>['0','1','2'].includes(key);
export function refreshWet(root,kind,draft,allowed,lang) {
  const t = labels[lang];
  root.querySelector('[data-'+kind+']').checked = draft.enabled;
  const tap = root.querySelector('[data-'+kind+'-tap]');
  tap.value = draft.pre ? 'pre' : 'post';
  tap.disabled = !draft.enabled;
  root.querySelector('.'+kind+'-levels').hidden = !draft.enabled;
  root.querySelector('[data-'+kind+'-note]').hidden = !draft.enabled || !draft.pre;
  if (!draft.enabled) { refreshNumericEntries(root); return; }
  for (const input of root.querySelectorAll('[data-'+kind+'-level]')) {
    const key = input.dataset[kind+'Level'];
    const send = isSend(key);
    input.disabled = send && !(allowed & (1<<key));
    input.value = send ? (input.disabled ? -60 : draft.sends[key]) : draft[key];
    const value = send ? (input.value==='-60' ? t.off : input.value+' dB') :
      input.value+(key.endsWith('Ms') ? ' ms' : '%');
    input.setAttribute('aria-valuetext',value);
    input.previousElementSibling.textContent = value;
  }
  refreshNumericEntries(root);
}

export function editWet(target,kind,draft) {
  if (target.disabled) return false;
  const key = target.dataset[kind+'Level'];
  if (target.matches('[data-'+kind+']')) draft.enabled = target.checked;
  else if (!draft.enabled) return false;
  else if (target.matches('[data-'+kind+'-tap]')) draft.pre = target.value==='pre';
  else if (fields[kind].includes(key)) draft[key] = target.valueAsNumber;
  else if (isSend(key)) draft.sends[key] = target.valueAsNumber;
  else return false;
  return true;
}

export function wetResult(lang,kind,proof,voices) {
  if (!proof) return '';
  const t = labels[lang];
  const timing = kind==='early' ? `${proof.taps} ${t.points} · ${duration}` :
    kind==='room' ? t.delayMs+' '+proof.delayMs+' ms' :
    `${t.sameMs} · ${proof.sameMs} ms / ${proof.sameFeedback}% · ${t.crossMs} · ${proof.crossMs} ms / ${proof.crossFeedback}%`;
  return `<p data-${kind}-result>${t[kind]} · ${voices(proof.mask)} · ${proof.pre ? t.pre : t.post}
    · ${timing} · ${t.peak}
    <b>${proof.peakDb===null ? t.silent : proof.peakDb.toFixed(2)+' dBFS'}</b>
    ${proof.truncated ? ' · '+t.cut : ''}</p>`;
}
