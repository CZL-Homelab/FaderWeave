// SPDX-License-Identifier: AGPL-3.0-only
import { platform } from './host.mjs';
import { btn, db, esc, icon, name, tag } from '../console/ui.mjs';

const limit = 12;
const shortcut = /^(?:Ctrl\+(?:Shift\+)?[0-9A-RT-X]|Shift\+\d|Num\d|(?:Ctrl\+)?F(?:2|3|[6-9]|1[0-2]))$/;
export const isShortcut = key => typeof key === 'string' && key !== 'F8' && shortcut.test(key);
export const isGlobalKey = key => isShortcut(key) && /^Ctrl\+(?:F(?:2|3|[6-9]|10|11)|Shift\+[A-Z0-9])$/.test(key);
const guard = ok => { if (!ok) throw Error('Invalid macro'); };
const clean = text => text.replace(/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu,'').trim().slice(0,32);

// Physical keys avoid accidental layout changes. Reserve bare F8 and existing app
// shortcuts (including Ctrl+Shift+Z), and leave OS and IME shortcuts alone.
export function macroKey(event) {
  if (event.repeat || event.isComposing || event.metaKey || event.altKey || event.defaultPrevented) return '';
  if (/^Numpad\d$/.test(event.code) && event.key && !/^\d$/.test(event.key)) return '';
  const key = event.code?.replace(/^(?:Key|Digit)/,'').replace('Numpad','Num');
  const chord = (event.ctrlKey ? 'Ctrl+' : '') + (event.shiftKey ? 'Shift+' : '') + key;
  return isShortcut(chord) ? chord : '';
}

// Compile only a bounded list of local assignments. No script engine,
// filesystem access, external commands or calls to Voicemeeter.
function parse(mix, request) {
  guard(typeof request === 'string' && request.length <= 360);
  const lines = request.split(/[;\r\n]/).map(line=>line.trim()).filter(Boolean);
  guard(lines.length && lines.length <= 6);
  const subjects = new Map();
  function bind(item) {
    guard(item?.local && typeof item.target === 'string');
    subjects.set(item.id, item.target);
  }
  const steps = lines.map(line => {
    const parts = /^(strip|bus)(?:\[(\d)\]|\((\d)\))\.(mute|solo|gain|[ab][1-5])\s*(=|\+=|-=)\s*([+-]?\d{1,2}(?:\.\d{1,2})?)$/i.exec(line);
    guard(parts);
    const [,type,bracket,paren,property,op,raw] = parts;
    const index = Number(bracket ?? paren);
    const input = type.toLowerCase() === 'strip';
    const source = (input ? mix.inputs : mix.buses)[index];
    bind(source);
    let field = property.toLowerCase(), target = source;
    const amount = Number(raw);
    if (field === 'gain') {
      guard(op === '=' ? amount >= -60 && amount <= 12 : amount >= 0 && amount <= 72);
    } else {
      guard(op === '=' ? amount === 0 || amount === 1 : op === '+=' && amount === 1);
      if (field === 'solo') guard(input);
      else if (field !== 'mute') {
        guard(input);
        const bus = mix.buses.find(item=>item.code === property.toUpperCase());
        bind(bus);
        target = mix.edges.find(edge=>edge.sourceNode === source.id && edge.destinationNode === bus.id);
        guard(target);
        field = 'enabled';
      }
    }
    const normalized = (input ? 'Strip' : 'Bus') + '[' + index + '].' + property.toUpperCase() + op + amount + ';';
    return {source,target,field,op,amount,normalized};
  });
  return { steps, bindings:[...subjects], request:steps.map(step=>step.normalized).join('\n') };
}

function definition({title='',key='',global},parsed) {
  guard(typeof title === 'string' && (key === '' || isShortcut(key)));
  const button = {title:clean(title),key,request:parsed.request,bindings:parsed.bindings};
  if (global === true && isGlobalKey(key)) button.global = true;
  return button;
}

export function createMacro(mix, button) {
  return definition(button,parse(mix,button.request));
}

// Accept a single action or an exact pair of opposite boolean assignments.
// Derive toggles from the actual mix; importing never executes an init request.
export function macroFromRequests(mix, {title, key, on, off=''}) {
  guard(typeof off === 'string');
  if (!off.trim()) return createMacro(mix,{title,key,request:on});
  const a = parse(mix,on).steps, b = parse(mix,off).steps;
  guard(a.length === 1 && b.length === 1);
  const [first] = a, [last] = b;
  guard(first.target === last.target && first.field === last.field && first.field !== 'gain');
  guard(first.op === '=' && last.op === '=' && first.amount !== last.amount);
  return createMacro(mix,{title,key,request:first.normalized.replace(/=[01];$/,'+=1;')});
}

function checked(mix, button) {
  const parsed = parse(mix,button.request);
  guard(Array.isArray(button.bindings) && button.bindings.length === parsed.bindings.length);
  for (const [i,[id,target]] of parsed.bindings.entries()) {
    const saved = button.bindings[i];
    guard(Array.isArray(saved) && saved[0] === id && saved[1] === target);
  }
  return parsed;
}

export function cleanMacros(mix, {forSave=false}={}) {
  const items = [], keys = new Set();
  if (!Array.isArray(mix.macros)) return items;
  for (const button of mix.macros.slice(0,limit)) {
    try {
      const parsed = checked(mix,button);
      if (forSave && parsed.bindings.some(([,target])=>target.startsWith('a:'))) continue;
      const value = definition(button,parsed);
      if (value.key && keys.has(value.key)) continue;
      keys.add(value.key);
      items.push(value);
    } catch { /* Reject the entire button if any assignment or identity is invalid. */ }
  }
  return items;
}

// Only call for an explicit assignment in this same scene. A previously
// bound endpoint must retain its exact identity, even at the same slot.
export function rebindMacros(before,after) {
  const targets = new Map([...after.inputs,...after.buses].map(item=>[item.id,item.target]));
  const macros = cleanMacros(before).map(button=>({
    ...button, bindings:button.bindings.map(([id,target])=>[id,target || targets.get(id)])
  }));
  return cleanMacros({...after,macros});
}

export function runMacro(mix, button) {
  // Resolve every step before changing any value. The caller wraps this in one
  // shared edit so audio, both views and undo history see a single transaction.
  const {steps} = checked(mix,button);
  for (const {field,op,amount,target} of steps) {
    if (field === 'gain') {
      const next = op === '=' ? amount : target.gain + (op === '+=' ? amount : -amount);
      target.gain = Math.min(12,Math.max(-60,Math.round(next * 100) / 100));
    } else {
      target[field] = op === '=' ? Boolean(amount) : !target[field];
    }
  }
}

export function mountMacros({model,apply,show,panel,globals}) {
  const text = (zh,en) => model.lang === 'zh' ? zh : en;
  const field = id => panel.querySelector('#macro-' + id);
  const local = () => !model.live && model.mix?.inputs[0]?.local;
  const caption = () => text('宏按钮','Macro Buttons');
  const title = label => `<div class="modal-title"><h2 id="panel-title">${icon('matrix')}${label}</h2>
    ${btn('cancel-panel','close',model.t('close'))}</div>`;
  const command = (action,label,attrs='') => `<button type="button" data-action="macro-${action}" ${attrs}>${label}</button>`;
  const inside = () => panel.open && panel.dataset.form === 'macros';
  const globalHint = () => text('全局键可用 Ctrl + F2、F3、F6–F11 或 Ctrl + Shift + 字母或数字（保留 S、Y、Z）。',
    'For global use, choose Ctrl + F2, F3 or F6–F11, or Ctrl + Shift + a digit or letter except S, Y and Z.');
  let context, editing, recording = false;
  const listing = () => inside() && editing === null && context === model.positions && local();
  function capture(value) {
    if (recording === value) return;
    recording = value;
    globals.edit(value);
  }
  function cancel() {
    editing = context = null;
    capture(false);
  }
  function error(message) {
    const area = field('error');
    area.hidden = !message;
    area.textContent = message;
  }
  function card(button,index) {
    const {steps} = checked(model.mix,button);
    const {source,target,field,op,amount} = steps[0];
    const action = field === 'enabled' ? model.mix.buses.find(bus=>bus.id === target.destinationNode).code :
      field === 'gain' ? (op === '=' ? '' : op[0]) + amount + ' dB' : model.t(field === 'solo' ? 'soloButton' : 'mute');
    const extra = steps.length === 1 ? '' : ' +' + (steps.length - 1);
    const label = tag(source) + ' · ' + action + extra;
    const edit = text('编辑','Edit') + ' ' + (index + 1);
    const toggle = text('全局','Global');
    return `<div class="macro-cell" data-role="${esc(source.role)}" data-id="${index}">
      <button class="macro-pad" data-action="macro-run" data-id="${index}" title="${esc(button.request)}">
        <span><kbd>${button.key || '—'}</kbd><b></b></span>
        <strong dir="auto">${esc(button.title) || label}</strong>
        <small dir="auto">${button.title ? label : name(source,model.t)}</small>
      </button>${btn('macro-edit','settings',edit,'',`data-id="${index}"`)}
      ${platform.shortcuts ? command('global',`<i aria-hidden="true"></i>${toggle}<small></small>`,
        `class="macro-global" data-id="${index}" title="${globalHint()}" ${isGlobalKey(button.key) ? '' : 'disabled'}`) : ''}
    </div>`;
  }
  // Do not replace the dialog, steal focus or reset scroll on host updates.
  function refresh() {
    if (!listing()) return;
    const buttons = cleanMacros(model.mix);
    const labels = {
      active:text('已生效','Active'), busy:text('已占用','In use'), waiting:text('注册中','Pending'),
      idle:text('待启动','On start'), off:text('仅窗口','Window')
    };
    let conflict = false;
    for (const cell of panel.querySelectorAll('.macro-cell')) {
      const button = buttons[cell.dataset.id];
      if (!button) continue;
      const [{field,target}] = checked(model.mix,button).steps;
      const pad = cell.querySelector('.macro-pad');
      pad.querySelector('b').textContent = field === 'gain' ? db(target.gain) + ' dB' : target[field] ? text('开','On') : text('关','Off');
      if (field !== 'gain') pad.setAttribute('aria-pressed',String(target[field]));
      const toggle = cell.querySelector('.macro-global');
      if (!toggle) continue;
      const state = button.global ? globals.state(button.key) : 'off';
      const status = toggle.disabled ? text('需改键','Set key') : labels[state];
      cell.dataset.global = state;
      toggle.setAttribute('aria-pressed',String(!!button.global));
      toggle.setAttribute('aria-label',[text('全局','Global'),button.key || button.title,status].join(' · '));
      toggle.querySelector('small').textContent = status;
      if (state === 'busy') conflict = true;
    }
    field('conflict').hidden = !conflict;
  }
  function open() {
    if (!local()) return;
    capture(false);
    context = model.positions;
    editing = null;
    const buttons = cleanMacros(model.mix);
    const hint = model.mix.probe ? text('试运行的按钮仅在本次试运行中有效。','Test buttons last for this silent test only.') :
      text('请保存场景以保留按钮。改绑设备会移除关联按钮，应用进程按钮仅本次有效。',
        'Save the scene to keep buttons. Rebinding removes affected buttons. App targets are temporary.');
    const content = buttons.length ? `<div class="macro-grid">${buttons.map(card).join('')}</div>` :
      `<section class="macro-empty">${icon('matrix',24)}
        <strong>${text('第一路输入的静音与独听，第一条总线的音量增减',
          'Mute or solo input 1 and adjust the first bus level')}</strong>
        ${command('starter',text('添加四个常用按钮','Add four starter buttons'))}
      </section>`;
    show('macros',title(caption()) + `<p>${platform.shortcuts ? text('快捷键默认仅在窗口内生效。开启「全局」后，混音或静音试运行期间可在后台使用。',
      'Shortcuts work in Studio by default. Enable Global for background use during mixing or a silent test.') :
      text('快捷键仅在窗口内生效。','Shortcuts work while Studio is focused.')} ${hint}</p>
      <div id="macro-conflict" role="status" hidden><span>${text('部分全局快捷键已被占用。释放按键后请手动重试，或编辑按钮换键。',
        'Some global shortcuts are in use. Free them and retry, or edit the affected buttons.')}</span>
        ${command('retry',text('重试','Retry'))}</div>
      ${content}<div class="form-actions"><small class="push">${buttons.length} / ${limit}</small>
      ${command('new',icon('plus',16)+text('新建按钮','New button'),`class="primary" ${buttons.length >= limit ? 'disabled' : ''}`)}
      </div>`);
    refresh();
  }
  function edit(index) {
    const {mix,t} = model;
    const button = cleanMacros(mix)[index];
    editing = index;
    const options = (items,type)=>items.map((item,i)=>
      `<option value="${type}[${i}]">${tag(item)} · ${name(item,t)}</option>`).join('');
    const label = text('按钮名称','Button name');
    const key = text('快捷键','Shortcut');
    const requests = text('操作指令','Requests');
    show('macros',title(button ? text('编辑按钮','Edit button') : text('新建按钮','New button')) +
      `<div class="macro-editor">
        <div><label>${label}<input id="macro-title" maxlength="32" placeholder="${text('自动命名','Automatic')}"
          value="${esc(button?.title || '')}" autocomplete="off"></label>
        <label>${key}<input id="macro-key" readonly value="${button?.key || ''}"
          placeholder="${text('按下组合键','Press a shortcut')}"></label></div>
        <small>${text('支持 Ctrl + 字母或数字、Shift + 数字、小键盘数字、F6 或 Ctrl + F6 等。按 Delete 清除。',
          'Try Ctrl + letter or digit, Shift + digit, a numpad digit, F6 or Ctrl + F6. Delete clears the key.')}</small>
        <label class="macro-opt-in" ${platform.shortcuts ? '' : 'hidden'}><input id="macro-global" type="checkbox" ${button?.global ? 'checked' : ''}
          ${isGlobalKey(button?.key) ? '' : 'disabled'}>
          <span>${text('全局快捷键','Global shortcut')}<small>${globalHint()}</small></span></label>
        <div class="macro-builder">
          <select id="macro-target" aria-label="${text('目标','Target')}">${options(mix.inputs,'Strip')}${options(mix.buses,'Bus')}</select>
          <select id="macro-command" aria-label="${text('操作','Action')}"></select>
          ${command('append',icon('plus',16)+text('添加','Add'))}
        </div>
        <label>${requests}<textarea id="macro-request" maxlength="360" spellcheck="false" rows="4"
          placeholder="Strip[0].Mute+=1;">${esc(button?.request || '')}</textarea></label>
        <small>${text('从 0 开始编号，每个按钮最多 6 条。支持静音、独听、音量和发送。切换用 +=1，开关用 =1 或 =0。',
          'Use zero-based indices and up to 6 requests for Mute, Solo, Gain and sends. Toggle with +=1 or set with =1 or =0.')}</small>
        <p id="macro-error" role="alert" hidden></p>
      </div><div class="form-actions">
        ${button ? command('delete',icon('trash',16)+text('移除按钮','Remove button'),'class="push"') : ''}
        ${command('back',t('cancel'))}${command('save',icon('check',16)+text('应用按钮','Apply button'),'class="primary"')}
      </div>`);
    const target = field('target');
    const choicesForTarget = () => {
      const choices = [['Mute+=1',t('mute')],['Gain-=3','−3 dB'],['Gain+=3','+3 dB']];
      if (target.value.startsWith('Strip')) {
        choices.push(['Solo+=1',t('soloButton')],...mix.buses.map(bus=>[bus.code+'+=1',text('发送到 ','Send to ')+bus.code]));
      }
      field('command').innerHTML = choices.map(([value,title])=>`<option value="${esc(value)}">${esc(title)}</option>`).join('');
    };
    target.addEventListener('change',choicesForTarget);
    choicesForTarget();
    field('key').addEventListener('focus',()=>capture(true));
    field('key').addEventListener('blur',()=>capture(false));
    field('title').focus();
  }
  function change(buttons) {
    capture(false);
    apply(()=>{ model.mix.macros = buttons; });
    open();
  }
  function fire(button) {
    apply(()=>runMacro(model.mix,button));
    refresh();
  }
  function fireGlobal(button) {
    if (local() && !recording && button.global === true && isGlobalKey(button.key)) fire(button);
  }
  function handle(key,id) {
    if (key === 'macros') { open(); return true; }
    if (!key.startsWith('macro-')) return false;
    if (!local() || !inside() || context !== model.positions) return true;
    const mix = model.mix;
    const buttons = cleanMacros(mix);
    const index = Number(id);
    if (editing === null) {
      if (key === 'macro-run' && buttons[index]) fire(buttons[index]);
      if (key === 'macro-global' && isGlobalKey(buttons[index]?.key)) {
        const button = buttons[index];
        if (button.global) delete button.global;
        else button.global = true;
        apply(()=>{ mix.macros = buttons; });
        refresh();
      }
      if (key === 'macro-retry' && !field('conflict').hidden) {
        globals.retry();
        refresh();
      }
      if (key === 'macro-edit' && buttons[index]) edit(index);
      if (key === 'macro-new' && buttons.length < limit) edit(buttons.length);
      if (key === 'macro-starter' && !buttons.length) {
        change(['Strip[0].Mute+=1','Strip[0].Solo+=1','Bus[0].Gain-=3','Bus[0].Gain+=3']
          .map((request,i)=>createMacro(mix,{request,key:'Ctrl+'+(i+1)})));
      }
    } else if (key === 'macro-back') open();
    else if (key === 'macro-delete') change(buttons.filter((_,i)=>i !== editing));
    else if (key === 'macro-append') {
      const box = field('request');
      const value = (box.value.trim() ? box.value.trim()+'\n' : '') + field('target').value+'.'+field('command').value+';';
      if (value.length > 360 || value.split(/[;\r\n]/).filter(Boolean).length > 6) {
        error(text('最多可添加 6 条操作。','Up to 6 requests per button.'));
      } else {
        box.value = value;
        box.scrollTop = box.scrollHeight;
        error('');
      }
    } else if (key === 'macro-save') {
      const key = field('key').value;
      if (key && buttons.some((b,i)=>i !== editing && b.key === key)) {
        error(text('快捷键已被其他按钮占用。','Another button uses this shortcut.'));
        return true;
      }
      try {
        buttons[editing] = createMacro(mix,{key,title:field('title').value,request:field('request').value,
          global:field('global').checked});
      } catch {
        error(text('请添加有效指令并核对目标、范围和语法。','Check requests, target indices, ranges and syntax.'));
        return true;
      }
      change(buttons);
    }
    return true;
  }

  document.addEventListener('keydown',event=>{
    if (!local() || event.isComposing || (event.key === 'F8' && !macroKey(event))) return;
    if (inside() && event.target.id === 'macro-key') {
      if (['Escape','Tab','Alt','Meta','Shift','Control'].includes(event.key)) return;
      const key = macroKey(event);
      event.preventDefault();
      event.stopImmediatePropagation();
      if (event.repeat) return;
      if (key || ['Delete','Backspace'].includes(event.key)) {
        if (event.target.value !== key) field('global').checked = false;
        field('global').disabled = !isGlobalKey(key);
        event.target.value = key;
        error('');
      } else error(text('此按键已保留或不受支持。','Reserved or unsupported shortcut.'));
      return;
    }
    const key = macroKey(event);
    if (!key) return;
    if (event.target.closest?.('input:not([type="range"]),select,textarea,[contenteditable]')) return;
    if (panel.open && (!inside() || editing !== null || context !== model.positions)) return;
    if ([...document.querySelectorAll('dialog[open]')].some(dialog=>dialog !== panel)) return;
    const buttons = cleanMacros(model.mix);
    const index = buttons.findIndex(item=>item.key === key);
    if (index === -1) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (buttons[index].global && ['active','waiting'].includes(globals.state(key))) return;
    fire(buttons[index]);
  },true);
  return {open,handle,cancel,refresh,fireGlobal};
}
