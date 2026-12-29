// SPDX-License-Identifier: AGPL-3.0-only
import { name, tag } from '../console/ui.mjs';
import { macroKey } from './macros.mjs';
import { platform } from './host.mjs';

const chords=['Ctrl+F2','Ctrl+F3','Ctrl+F6','Ctrl+F7','Ctrl+F9','Ctrl+F10','Ctrl+F11'];
export const holdMessages = {
  holdTitle:['按住键','Hold keys'], holdTalk:['按住说话','Push to talk'], holdCough:['按住闭麦','Hold to mute'],
  holdGlobal:['Windows 全局 · 本轮','Windows global · this run'], holdOff:['不使用','Off'],
  holdArm:['启用本轮按住键','Enable for this run'], holdClear:['硬静音并解除绑定','Mute and unbind'],
  holdWindow:['仅限窗口','In window'], holdConflict:['按键冲突 · 门控已关闭','Key conflict · gate closed'],
  holdShut:['按住门控已关闭','Hold gate closed'], holdOpen:['按住门控已放行','Hold gate open'],
  holdLost:['失焦保护 · 再按一次咳嗽键并松开','Focus lost · press and release the cough key again'],
  holdNote:['按住说话默认关闭门控，单次最长 30 秒。按住闭麦和手动静音优先。失焦时闭麦保持。解除绑定会硬静音此路。','Push to talk opens the gate for up to 30 seconds per press. Cough and manual mute take priority. Losing focus keeps a cough muted. Unbinding mutes this strip.'],
  holdReady:['先开始混音或内存测试。建议启动前手动静音，绑定后再解除。','Start a mix or silent test. Mute before starting and unmute after binding.'],
  holdChoose:['选择已分配输入和至少一个未被宏使用的不同按键。','Choose an assigned input and distinct keys unused by macros.']
};

export function mountHolds({model,state,panel,post,apply,render}) {
  const el = selector=>panel.querySelector(selector);
  let binding,epoch=0;
  const pressed = new Map();
  const running = ()=>!model.live && state.phase==='running';
  const send = (op,extra={})=>post({action:'hold',run:state.run,epoch,op,...extra});
  function reset() {
    binding = state.hold = model.holdKeys = null;
    pressed.clear();
  }
  function open() {
    const {mix,t} = model;
    const options = mix.inputs.map((item,index)=>item.target ?
      `<option value="${index+1}" ${model.selected===item.id?'selected':''}>${tag(item)} · ${name(item,t)}</option>` : '').join('');
    const picker = (id,label,key)=>`<label>${t(label)}<select id="${id}"><option value="">${t('holdOff')}</option>
      ${chords.map(c=>`<option ${c===key?'selected':''}>${c}</option>`).join('')}</select></label>`;
    let body = `<p>${t('holdReady')}</p>`;
    if (binding) {
      const {slot,talk,cough,global} = binding;
      body = `<h3>${tag(mix.inputs[slot-1])} · ${name(mix.inputs[slot-1],t)}</h3>
        <p>${t('holdTalk')} · ${talk||t('holdOff')}<br>${t('holdCough')} · ${cough||t('holdOff')}<br>${t(global?'holdGlobal':'holdWindow')}</p>
        <p role="status" data-hold-status></p><button data-action="hold-clear">${t('holdClear')}</button>`;
    } else if (running() && options) {
      body = `<div class="signal-fields"><label>${t('input')}<select id="hold-input">${options}</select></label>
        ${picker('hold-talk','holdTalk','Ctrl+F6')}${picker('hold-cough','holdCough','')}
        ${platform.name==='windows'?`<label><input type="checkbox" id="hold-global"> ${t('holdGlobal')}</label>`:''}</div>
        <button class="primary" data-action="hold-arm">${t('holdArm')}</button>`;
    }
    el('.signal-page').innerHTML=`<p>${t('holdNote')}</p>${body}`;
    paint();
  }
  function paint() {
    if (!state.hold) return;
    for (const field of document.querySelectorAll('[data-hold-status]')) {
      field.textContent=model.t(state.hold.label);
      field.classList.toggle('blocked',state.hold.closed);
    }
  }
  function receive(data) {
    if (!binding || !running() || data.run!==state.run || data.epoch!==epoch ||
        (data.slot && data.slot!==binding.slot)) return;
    if (!data.slot) { reset(); render(); }
    else {
      const first = !state.hold;
      const label = data.conflict ? 'holdConflict' : data.latched ? 'holdLost' : data.closed ? 'holdShut' : 'holdOpen';
      state.hold={label,closed:data.closed,slot:data.slot};
      if (first) render();
    }
    if (el('[data-action="hold-arm"],[data-action="hold-clear"]') && (!binding || el('[data-action="hold-arm"]'))) open();
    paint();
  }
  function handle(key) {
    if (!running()) return false;
    if (key==='hold-arm' && !binding) {
      const slot=+el('#hold-input').value, talk=el('#hold-talk').value, cough=el('#hold-cough').value;
      const keys=[talk,cough].filter(Boolean);
      if (talk===cough || !model.mix.inputs[slot-1]?.target || keys.some(k=>!chords.includes(k)) ||
          model.mix.macros?.some(button=>keys.includes(button.key))) {
        el('#form-error').hidden=false;
        el('#form-error').textContent=model.t('holdChoose');
        return true;
      }
      el('#form-error').hidden=true;
      model.holdKeys=keys;
      binding={slot,talk,cough,global:Boolean(el('#hold-global')?.checked)};
      ++epoch;
      send('arm',binding);
    } else if (key==='hold-clear' && binding) {
      const input=model.mix.inputs[binding.slot-1];
      if (!input.mute) apply(()=>{ input.mute=true; });
      send('clear');
    } else return false;
    return true;
  }
  document.addEventListener('keydown',event=>{
    if (!binding || binding.global || !running() || !state.hold) return;
    const key=macroKey(event);
    if (!key || !model.holdKeys.includes(key) || pressed.has(event.code)) return;
    // Only a close action can cross the device picker, including its search
    // box. A dialog must never open a mic in response to a talk key.
    const closeMic=key===binding.cough && panel.open &&
      ['pick-device','device-review','scan'].includes(panel.dataset.form);
    if (!closeMic && (document.querySelector('dialog[open]') ||
        event.target.closest?.('input:not([type="range"]),select,textarea,[contenteditable]'))) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    pressed.set(event.code,key);
    send('key',{key,down:true});
  },true);
  document.addEventListener('keyup',event=>{
    if (!binding || !running()) return;
    for (const [code,key] of pressed) {
      if (code!==event.code && event.key!=='Control') continue;
      pressed.delete(code);
      send('key',{key,down:false});
    }
  },true);
  function lose() {
    if (!binding || !running() || binding.global) return;
    pressed.clear();
    send('lost');
  }
  window.addEventListener('blur',lose);
  document.addEventListener('visibilitychange',()=>{ if (document.hidden) lose(); });
  return {open,handle,receive,reset};
}
