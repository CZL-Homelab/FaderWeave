// SPDX-License-Identifier: AGPL-3.0-only
const labels = {
  zh:{
    title:'人声共享混响', tap:'发送位置', post:'B 推子后', pre:'B 推子前',
    hint:'纯湿返回 · 仅当前听众 · 静音会清除共享尾音',
    before:'沿用 A 的发送电平。带发送效果的人声只支持推子后。',
    delay:'预延迟', decay:'衰减长度', off:'关', send:'混响发送',
    silent:'无湿声', peak:'总线前湿声采样峰值', cut:'已截断尾音'
  },
  en:{
    title:'Shared voice reverb', tap:'Send position', post:'Post B fader', pre:'Pre B fader',
    hint:'Wet only · This listener only · Muting clears the shared tail',
    before:'Keeps the A send level. Voice inserts require post-fader.',
    delay:'Pre-delay', decay:'Decay', off:'Off', send:'Reverb send',
    silent:'No wet signal', peak:'Wet sample peak before bus', cut:'Tail cleared'
  }
};

export const newRoom = ()=>({enabled:false,pre:false,sends:[-15,-15,-15],delayMs:20,decay:50});

export function roomSettings(room,allowed) {
  const {pre,sends,delayMs,decay} = room;
  return {pre,delayMs,decay,sends:sends.map((db,i)=>allowed & (1<<i) ? db : -60)};
}

export function validRoom(proof,settings) {
  if (!proof || proof.pre!==settings.pre || proof.delayMs!==settings.delayMs || proof.decay!==settings.decay ||
      !Array.isArray(proof.sends) || proof.sends.length!==3 || typeof proof.truncated!=='boolean' ||
      !(proof.peakDb===null || (Number.isFinite(proof.peakDb) && proof.peakDb<=97)) ||
      !Number.isInteger(proof.mask) || proof.mask<1 || proof.mask>7) return false;
  // A held mute can reduce the native set. It cannot reopen a closed send.
  return settings.sends.every((db,i)=>db===proof.sends[i] && (db>-60 || !(proof.mask & (1<<i))));
}

export function roomControls(model) {
  const t = labels[model.lang];
  const slider = (key,title,min,max,unit)=>`<label>
    <span>${title}</span><output></output>
    <input type="range" min="${min}" max="${max}" step="1" data-room-level="${key}"
      aria-label="${title} · ${unit}"></label>`;
  return `<div class="submix-guard">
    <label><input type="checkbox" data-room> ${t.title}</label>
    <select data-room-tap aria-label="${t.tap}" disabled>
      <option value="post">${t.post}</option><option value="pre">${t.pre}</option>
    </select><small>${t.hint}</small>
    <div class="room-levels" hidden>
      ${['hostMic','phoneMic','tabletMic'].map((key,i)=>slider(i,model.t(key),-60,0,t.send+' dB')).join('')}
      ${slider('delayMs',t.delay,0,100,'ms')}${slider('decay',t.decay,0,80,'%')}
    </div><small data-room-note hidden>${t.before}</small></div>`;
}

export function refreshRoom(root,room,allowed,lang) {
  const t = labels[lang];
  root.querySelector('[data-room]').checked = room.enabled;
  const tap = root.querySelector('[data-room-tap]');
  tap.value = room.pre ? 'pre' : 'post';
  tap.disabled = !room.enabled;
  root.querySelector('.room-levels').hidden = !room.enabled;
  root.querySelector('[data-room-note]').hidden = !room.enabled || !room.pre;
  if (!room.enabled) return;
  for (const input of root.querySelectorAll('[data-room-level]')) {
    const key = input.dataset.roomLevel;
    const send = ['0','1','2'].includes(key);
    input.disabled = send && !(allowed & (1<<key));
    input.value = send ? (input.disabled ? -60 : room.sends[key]) : room[key];
    const value = send ? (input.value==='-60' ? t.off : input.value+' dB') :
      input.value+(key==='delayMs' ? ' ms' : '%');
    input.setAttribute('aria-valuetext',value);
    input.previousElementSibling.textContent = value;
  }
}

export function editRoom(target,room) {
  if (target.disabled) return false;
  const key = target.dataset.roomLevel;
  if (target.matches('[data-room]')) room.enabled = target.checked;
  else if (!room.enabled) return false;
  else if (target.matches('[data-room-tap]')) room.pre = target.value==='pre';
  else if (key==='delayMs' || key==='decay') room[key] = target.valueAsNumber;
  else if (['0','1','2'].includes(key)) room.sends[key] = target.valueAsNumber;
  else return false;
  return true;
}

export function roomResult(lang,proof,voices) {
  if (!proof) return '';
  const t = labels[lang];
  return `<p data-room-result>${t.title} · ${voices(proof.mask)} · ${proof.pre ? t.pre : t.post}
    · ${t.delay} ${proof.delayMs} ms · ${t.peak}
    <b>${proof.peakDb===null ? t.silent : proof.peakDb.toFixed(2)+' dBFS'}</b>
    ${proof.truncated ? ' · '+t.cut : ''}</p>`;
}
