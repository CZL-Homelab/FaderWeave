// SPDX-License-Identifier: AGPL-3.0-only
import { trace } from '../../packages/routes/mix.mjs';
import { name } from '../console/ui.mjs';
import { listenerPolicy, listenerVoices, musicDuckKeys } from './interview.mjs';
import { returns, newRoom, newEcho, newEarly, wetSettings, wetControls, refreshWet, editWet, validWet, wetResult } from './ambience.mjs';
import { bindNumericEntries, refreshNumericEntries } from '../console/numeric-entry.mjs';

const copy = {
  zh:{
    title:'听众', choices:['本机监听','节目 · OBS','手机返听','平板返听'],
    help:'沿用当前效果和发送。原有静音、独听与断线优先。',
    guest:'三路预览均排除本人及可能含本人的 OBS 回传。原路由不变。',
    self:'本人已排除', unknown:'回传未核实', unsafe:'无法核实返听路径',
    modes:['跟随','偏移','独立'], closed:'路径关闭', off:'关', reset:'重置子混音',
    protect:'前瞻真峰值保护', delay:'仅 B 路增加 5 ms · 240 帧', bypass:'旁路 · 0 ms',
    duck:'人声压低伴奏', timing:'仅 B 路播放器 · 起效 10 ms · 恢复 180 ms · 最多压低 12 dB',
    mode:'压低范围', full:'全频', mid:'动态均衡 · 500 Hz', centre:'500 Hz 中心最大衰减',
    shape:'固定频带 · 邻近频率的电平和相位也会变化',
    keys:'触发人声', cut:'伴奏最大衰减', none:'需要接通人声和播放器',
    peaks:'B 路匹配前 · 真峰值估计', reduction:'最大衰减', meter:'原采样限幅保持 −1 dBFS'
  },
  en:{
    title:'Listener', choices:['Local monitor','Programme · OBS','Phone monitor','Tablet monitor'],
    help:'Keeps effects and sends. Mutes, Solo and closed paths take priority.',
    guest:'All three previews exclude self and the unverified OBS return. Original routes stay unchanged.',
    self:'Self excluded', unknown:'Unverified return', unsafe:'Unverified routing',
    modes:['Follow','Offset','Independent'], closed:'Path closed', off:'Off', reset:'Reset submix',
    protect:'Lookahead true-peak protection', delay:'B only · +5 ms · 240 frames', bypass:'Bypassed · 0 ms',
    duck:'Duck music under speech', timing:'B player only · 10 ms attack · 180 ms release · 12 dB maximum',
    mode:'Ducking range', full:'Full band', mid:'Dynamic EQ · 500 Hz', centre:'Max cut at 500 Hz',
    shape:'Fixed band · Level and phase also change at nearby frequencies',
    keys:'Voice triggers', cut:'Max music cut', none:'Open a voice and the player',
    peaks:'B before matching · True peak est.', reduction:'Max reduction', meter:'Sample limiter stays at −1 dBFS'
  }
};
const modes = ['follow','offset','independent'];
const clamp = db=>Math.max(-60,Math.min(12,Math.round(db*10)/10));
const db = n=>n.toFixed(1);

// A local draft. The original mix, graph and controls never receive these values.
export function programmeDraft(model,onEdit) {
  const root = document.createElement('div');
  root.className = 'programme-draft';
  const banks = new Map();
  let bank, listener = 2;
  const guarded = ()=>listener===2 && bank.protect;
  function reset() {
    bank = {slots:model.mix.inputs.map(()=>({mode:'follow',value:0})),protect:false,duck:false,range:'full',
      room:newRoom(),echo:newEcho(),early:newEarly()};
    banks.set(listener,bank);
  }
  function faderLevels() {
    return model.mix.inputs.map(({gain},i)=>{
      const {mode,value} = bank.slots[i];
      const target = mode==='follow' ? gain : mode==='offset' ? clamp(gain+value) : value;
      return [gain,target];
    });
  }
  function settings() {
    if (!listenerPolicy(model.mix,listener)) return null;
    const result = {listener,protect:guarded(),levels:faderLevels()};
    if (bank.duck) {
      result.duck = true;
      if (bank.range==='mid500') result.duckHz = 500;
    }
    if (returns.some(kind=>bank[kind].enabled)) {
      const allowed = listenerVoices(model.mix,listener,result.levels);
      for (const kind of returns) if (bank[kind].enabled) result[kind] = wetSettings(kind,bank[kind],allowed);
    }
    return result;
  }
  function voiceNames(keys) {
    return ['hostMic','phoneMic','tabletMic'].filter((_,i)=>keys & (1<<i)).map(key=>model.t(key)).join(' + ');
  }
  function refresh() {
    if (!root.isConnected) return;
    const t = copy[model.lang];
    const policy = listenerPolicy(model.mix,listener);
    const open = new Set(policy && trace(model.mix).filter(path=>path.bus===policy.bus && path.open)
      .map(path=>path.input.id));
    const levels = policy && faderLevels();
    root.querySelector('[data-listener]').value = String(listener);
    const hint = root.querySelector('[data-policy]');
    const message = !policy ? t.unsafe : policy.excluded ? t.guest : t.help;
    if (hint.textContent!==message) hint.textContent = message;
    for (const [i,row] of [...root.querySelectorAll('[data-fader]')].entries()) {
      const slot = bank.slots[i], [master,target] = levels?.[i] ?? [0,0];
      const excluded = policy && (policy.excluded & (1<<i));
      const active = !excluded && open.has(model.mix.inputs[i]?.id);
      const range = row.querySelector('input');
      row.querySelector('select').value = slot.mode;
      row.querySelector('select').disabled = !active;
      row.toggleAttribute('data-excluded',Boolean(excluded));
      range.disabled = !active || slot.mode==='follow';
      range.min = slot.mode==='offset' ? -24 : -60;
      range.value = slot.mode==='follow' ? master : slot.value;
      const output = row.querySelector('output');
      const label = excluded ? (i===3 ? t.unknown : t.self) :
        !active ? t.closed : db(master)+' → '+(target<=-60 ? t.off : db(target)+' dB');
      if (output.textContent!==label) output.textContent=label;
      row.querySelector('small').textContent = !active ? '' :
        slot.mode==='offset' ? (slot.value>0?'+':'')+db(slot.value)+' dB' : '';
    }
    const guard = root.querySelector('[data-protect]');
    guard.checked = guarded();
    guard.disabled = listener!==2;
    guard.closest('.submix-guard').hidden = guard.disabled;
    root.querySelector('[data-delay]').textContent = guarded() ? t.delay : t.bypass;
    const duck = root.querySelector('[data-duck]');
    duck.checked = bank.duck;
    const range = root.querySelector('[data-duck-range]');
    range.value = bank.range;
    range.disabled = !bank.duck;
    root.querySelector('[data-duck-shape]').hidden = !bank.duck || bank.range!=='mid500';
    const keys = bank.duck && musicDuckKeys(model.mix,listener,levels);
    const summary = root.querySelector('[data-duck-keys]');
    summary.textContent = !bank.duck ? '' : keys ? t.keys+' · '+voiceNames(keys) : t.none;
    const allowed = returns.some(kind=>bank[kind].enabled) ? listenerVoices(model.mix,listener,levels) : 0;
    for (const kind of returns) refreshWet(root,kind,bank[kind],allowed,model.lang);
    refreshNumericEntries(root);
  }
  function mount(anchor) {
    if (!bank || bank.slots.length!==model.mix.inputs.length) reset();
    const t = copy[model.lang];
    root.innerHTML = `<div class="submix-header"><label>${t.title} <select data-listener>
      ${t.choices.map((title,i)=>`<option value="${i+1}">A${i+1} · ${title}</option>`).join('')}</select></label>
      <small data-policy aria-live="polite"></small>
      <button type="button" data-reset-submix>${t.reset}</button></div>
      <div class="submix-faders">${model.mix.inputs.map((input,i)=>{
        const title = name(input,model.t);
        return `<div data-fader="${i}"><strong>${title}</strong>
          <select aria-label="${title} · ${t.title}">${modes.map((mode,j)=>
            `<option value="${mode}">${t.modes[j]}</option>`).join('')}</select>
          <input type="range" min="-60" max="12" step="0.1" data-numeric data-numeric-format="db" aria-label="${title} · dB">
          <output></output><small></small></div>`;
      }).join('')}</div>
      <div class="submix-guard"><label><input type="checkbox" data-duck> ${t.duck}</label>
        <select data-duck-range aria-label="${t.mode}">
          <option value="full">${t.full}</option><option value="mid500">${t.mid}</option>
        </select><small>${t.timing}</small><strong data-duck-keys></strong>
        <small data-duck-shape hidden>${t.shape}</small></div>
      ${returns.map(kind=>wetControls(model,kind)).join('')}
      <div class="submix-guard"><label><input type="checkbox" data-protect> ${t.protect}</label>
        <strong data-delay></strong><small>${t.meter}</small></div>`;
    bindNumericEntries(root);
    anchor.after(root);
    refresh();
  }
  root.addEventListener('click',event=>{
    if (!event.target.matches('[data-reset-submix]')) return;
    reset();
    onEdit();
    mount(root.previousElementSibling);
    root.querySelector('[data-reset-submix]').focus({preventScroll:true});
  });
  root.addEventListener('input',({target})=>{
    const row = target.closest('[data-fader]');
    if (target.matches('[data-listener]')) {
      const next = Number(target.value);
      if (next===listener || ![1,2,3,4].includes(next)) return;
      listener = next;
      bank = banks.get(listener);
      if (!bank) reset();
    } else if (target.matches('[data-duck-range]') && bank.duck && ['full','mid500'].includes(target.value)) {
      bank.range = target.value;
    } else if (target.matches('[data-duck]')) bank.duck = target.checked;
    else if (target.matches('[data-protect]') && !target.disabled) bank.protect = target.checked;
    else if (row && !target.disabled) {
      const index = Number(row.dataset.fader);
      const slot = bank.slots[index];
      if (target.matches('select') && modes.includes(target.value)) {
        const draft = settings();
        if (!draft) return;
        const [master,effective] = draft.levels[index];
        slot.mode = target.value;
        slot.value = slot.mode==='independent' ? effective :
          slot.mode==='offset' ? Math.max(-24,Math.min(12,effective-master)) : 0;
      } else if (target.matches('input[type=range]')) slot.value = Number(target.value);
      else return;
    } else if (!returns.some(kind=>editWet(target,kind,bank[kind]))) return;
    onEdit();
    refresh();
  });
  function valid(row) {
    const p = row.programme;
    const policy = listenerPolicy(model.mix,listener);
    if (!policy || !p || p.listener!==listener || p.excluded!==policy.excluded) return false;
    const expected = settings();
    for (const kind of returns)
      if (bank[kind].enabled ? !validWet(kind,p[kind],expected[kind]) : kind in p) return false;
    if (bank.duck && bank.range==='mid500' ? p.duckHz!==500 : 'duckHz' in p) return false;
    if (bank.duck) {
      const keys = musicDuckKeys(model.mix,listener,faderLevels());
      if (!Number.isInteger(p.voiceKeys) || p.voiceKeys<1 || p.voiceKeys>7 || (p.voiceKeys & ~keys) ||
          !Number.isFinite(p.duckReduction) || p.duckReduction<0 || p.duckReduction>12) return false;
    } else if ('voiceKeys' in p || 'duckReduction' in p) return false;
    return (
      [p.input,p.output,p.reduction].every(Number.isFinite) && p.reduction>=0 &&
      (guarded() ? row.latency===240 && p.output<=-1 :
        row.latency===0 && p.reduction===0 && p.input===p.output));
  }
  function summary(row) {
    const t = copy[model.lang], p = row.programme;
    const duck = bank.duck ? `<p data-duck-result>${t.keys} · ${voiceNames(p.voiceKeys)}
      · ${p.duckHz===500?t.centre:t.cut} <b>${p.duckReduction.toFixed(2)} dB</b></p>` : '';
    return `<p class="submix-results">${t.peaks} <b>${p.input.toFixed(2)} → ${p.output.toFixed(2)} dBTP</b>
      · ${t.reduction} <b>${p.reduction.toFixed(2)} dB</b></p>${duck}${returns.map(kind=>
        wetResult(model.lang,kind,p[kind],voiceNames)).join('')}`;
  }
  function clear() { root.remove(); banks.clear(); bank = undefined; listener = 2; }
  return {mount,clear,settings,valid,refresh,summary,hide:()=>root.remove()};
}
