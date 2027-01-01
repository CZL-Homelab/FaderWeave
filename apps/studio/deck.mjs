// SPDX-License-Identifier: AGPL-3.0-only
import { icon, db, esc } from '../console/ui.mjs';
import { layoutEditor, panelTools, quickCards } from './panel-view.mjs';
import { fields, validLook } from './panel-fields.mjs';
import { phases } from './recorder.mjs';
import { host } from './host.mjs';

const $ = selector=>document.querySelector(selector);
let view, native, editor, bank = 'inputs', layout = 0, meters = [], expiry, waiting, pending;
const favorites = new Set();
// The three layouts keep their horizontal positions in this window only.
const offsets = [0,0,0];
const text = (zh,en)=>view?.lang === 'en' ? en : zh;
const words = (row)=>row.mute ? text('已静音','Muted') : text('静音','Mute');
const marker = (row)=>row.mute ? 'mute' : row.input ? row.role : 'monitor';

function rowCard(row) {
  const status = row.open + ' / ' + row.total;
  const hint = text('条路径已通','paths open');
  const label = esc(row.label);
  return `<article data-id="${row.id}" data-role="${esc(row.role)}" class="${row.mute?'muted':''}">
    <div class="copy"><span class="tile">${icon(marker(row),21)}</span>
      <div><strong dir="auto" title="${label}">${label}</strong>
        <small>${row.tag} <i>·</i> ${status} ${hint}</small></div>
      <button data-cmd="favorite" aria-label="${label} · ${text('常用','Favorite')}" aria-pressed="${favorites.has(row.id)}">${icon('star',20)}</button>
    </div>
    <div class="level" aria-hidden="true"><i></i></div>
    <div class="actions">
      <button data-cmd="mute" aria-label="${label} · ${row.mute ? text('解除静音','Unmute') : text('静音','Mute')}"
        aria-pressed="${row.mute}">${icon('mute',18)}${words(row)}</button>
      <div class="trim">
        <button data-cmd="down" aria-label="${label} −1 dB" ${row.gain<=-60?'disabled':''}>${icon('minus',19)}</button>
        <output>${db(row.gain)} <small>dB</small></output>
        <button data-cmd="up" aria-label="${label} +1 dB" ${row.gain>=12?'disabled':''}>${icon('plus',19)}</button>
      </div>
    </div>
  </article>`;
}

function tool(selector,glyph,title,pressed) {
  const button = $(selector);
  button.title = title;
  button.setAttribute('aria-label',title);
  if (pressed !== undefined) button.setAttribute('aria-pressed',String(pressed));
  button.innerHTML = icon(glyph,18);
}

function windowTools() {
  const small = native?.compact === true;
  const pinned = native?.pinned === true;
  document.body.classList.toggle('compact',small);
  document.body.classList.toggle('pinned',pinned);
  $('#head strong').textContent=native?.slot===2 ? 'FaderWeave · 2' : 'FaderWeave';
  $('#peer').hidden=![1,2].includes(native?.slot) || !!view.panel?.editing;
  $('#peer').textContent=native?.slot===2 ? text('找回副屏 1','Show pad 1') : text('打开副屏 2','Open pad 2');
  $('#pin').hidden = !native;
  $('#compact').hidden = !small && (!native || !view.panel?.cards?.length || view.panel.editing);
  tool('#pin','pin',pinned ? text('取消置顶','Unpin') : text('置顶','Pin on top'),pinned);
  tool('#compact',small?'fit':'deck',small ? text('展开','Expand') : text('紧凑模式','Compact'));
  $('#pin').insertAdjacentHTML('beforeend',`<span>${pinned ? text('已置顶','Pinned') : text('置顶','Pin')}</span>`);
}

function notice(message) {
  $('#notice').hidden = !message;
  $('#notice').textContent = message || '';
}
function drawEditor() {
  $('main').innerHTML = editor.render(view.rows,view.panel.processors,view.panel.cards);
  editorStatus();
}
function editorStatus() {
  $('[data-edit=undo]').disabled = !editor.canUndo();
  $('[data-panel=save]').disabled = !editor.valid();
  if (!editor.valid()) notice(text('短名限 12 个字符，可用文字、数字、空格、点、下划线和短横线。',
    'Use up to 12 letters, digits, spaces, dots, underscores or hyphens.'));
}
function paint() {
  const {mode,rows,lang,panel} = view;
  const idle = mode === 'idle', quick = panel?.index >= 0;
  const locked = !!panel?.locked, editing = !!panel?.editing;
  const focused = document.activeElement;
  const focusId = focused.closest('article')?.dataset.id;
  const field = focused.dataset.cmd;
  const oldScroll = document.scrollingElement.scrollTop;
  document.documentElement.lang = lang === 'zh' ? 'zh-Hans' : 'en';
  document.body.dataset.mode = mode;
  document.body.classList.toggle('locked',locked);
  document.body.classList.toggle('editing',editing);
  $('#phase').textContent = mode === 'probe' ? text('静音试运行','Silent test') :
    idle ? text('已停止','Stopped') : text('本机混音','Local mix');
  $('#lock').hidden = idle || editing;
  tool('#lock','lock',locked ? text('解锁','Unlock') : text('锁定','Lock'),locked);
  $('#lock').insertAdjacentHTML('beforeend',`<span>${$('#lock').title}</span>`);
  tool('#appearance','palette',text('小窗外观','Panel theme'));
  windowTools();
  $('nav').hidden = idle || editing;
  $('nav').inert = locked;
  const banks = [
    ['inputs',text('输入','Inputs'),rows.filter(row=>row.input)],
    ['outputs',text('输出','Outputs'),rows.filter(row=>!row.input)],
    ['favorites',text('常用','Favorites'),rows.filter(row=>favorites.has(row.id))],
    ['panel',text('悬浮窗','Panel')]
  ];
  $('nav').innerHTML = banks.map(([id,label,items])=>`<button data-bank="${id}" aria-pressed="${quick ? id==='panel' : id===bank}">
    ${label}${!quick && items ? `<span>${items.length}</span>` : ''}</button>`).join('');
  $('#tools').hidden = !quick;
  $('#tools').inert = locked;
  $('#tools').innerHTML = quick ? panelTools(view,text) : '';
  const main = $('main');
  if (main.hasAttribute('tabindex')) offsets[main.dataset.profile]=main.scrollLeft;
  if (idle) offsets.fill(0);
  const horizontal=quick && !editing && panel.flow==='row' && panel.cards.length>1;
  if (horizontal) {
    main.tabIndex=0;
    main.dataset.profile=panel.index;
    main.setAttribute('aria-label',text('单行卡片，可左右滚动','Card row, scroll horizontally'));
  } else {
    main.removeAttribute('tabindex');
    main.removeAttribute('aria-label');
  }
  main.inert = locked;
  main.className = editing ? 'draft' : quick ? panel.flow : '';
  if (editing) {
    editor ??= layoutEditor(panel,favorites,text);
    drawEditor();
  } else {
    editor = null;
    const active = banks.find(([id])=>id===bank)[2];
    main.innerHTML = idle ? `<section>${icon('deck',38)}<h1>${text('等待本机混音','Waiting for Studio')}</h1>
      <p>${text('在主窗口启动混音或采访演练，即可在这里控制静音和增益。','Start a mix or rehearsal in Studio to adjust mute and gain here.')}</p></section>` :
      quick ? quickCards(view,text) : active.map(rowCard).join('') ||
      `<section>${icon('star',32)}<h1>${text('把常用通道放在一起','Group your controls')}</h1>
      <p>${text('在输入或输出通道旁点星号。停止混音后清空此列表。','Star an input or output. Favorites clear when mixing stops.')}</p></section>`;
  }
  $('#hint').textContent = idle ? text('仅限本机 · 未开放网络访问','Local only · No network access') :
    locked ? text('控制已锁定','Controls locked') :
    quick && !panel.persistent ? text('存储不可用，布局暂存于本次运行','Storage unavailable · Layout kept in memory') :
    quick ? text('布局仅保存在本机','Layouts stay on this device') :
    text('每次调节 1 dB · 输入表显示静音前电平','1 dB steps · Input meters are pre-mute');
  const last = new Map(meters.map(m=>[m.key,m.peak]));
  meters = [];
  for (const article of main.querySelectorAll('article[data-id]')) {
    const {id,field:kind} = article.dataset;
    if (quick && !fields[kind].meter) continue;
    const key = id+':'+(kind||'peak');
    const meter = {key,kind,index:quick ? meters.length : rows.findIndex(row=>row.id===id),
      bars:article.querySelectorAll('.level i'),outputs:article.querySelectorAll('.peak span,.stereo span,.risk')};
    level(meter,last.get(key));
    meters.push(meter);
  }
  if (field && focusId) $(`[data-id="${focusId}"] [data-cmd="${field}"]`)?.focus({preventScroll:true});
  if (focused.dataset.bank) $('nav [aria-pressed=true]')?.focus({preventScroll:true});
  if (focused.dataset.layout) $('#tools [aria-pressed=true]')?.focus({preventScroll:true});
  if (focused.dataset.panel) $(editing?'#source':'[data-panel=edit]')?.focus({preventScroll:true});
  if (horizontal) main.scrollLeft=offsets[panel.index];
  document.scrollingElement.scrollTop = oldScroll;
}

function put(el,value) {
  if (el && el.textContent !== value) el.textContent = value;
}
function level(meter,peak) {
  const {bars,outputs,kind} = meter;
  const none = text('无数据','No data');
  meter.peak = peak;
  if (kind==='clip') {
    const state = !Number.isInteger(peak) ? none : peak===3 ? text('采样触顶 · 已限幅','Full scale · Limited') :
      peak & 1 ? text('采样触顶','Full scale') :
      peak & 2 ? text('已限幅','Limited') : text('未触顶','Below full scale');
    put(outputs[0],state);
    const alert = String(!!peak);
    if (outputs[0].dataset.alert !== alert) outputs[0].dataset.alert = alert;
    return;
  }
  const load = kind==='load';
  const reduction = kind==='reduction';
  for (let i=0;i<bars.length;i++) {
    const sample = kind==='stereo' ? peak?.[i] : peak;
    const valid = Number.isFinite(sample);
    const [min,max] = fields[kind || 'peak'].range;
    // A reduction bar fills with the amount being reduced, not the level.
    const scale = valid ? (reduction ? Math.min(1,Math.abs(sample)/(max-min))
      : Math.min(1,Math.max(0,(sample-min)/(max-min)))) : 0;
    const transform = 'scaleX('+Number(scale.toFixed(3))+')';
    if (bars[i].style.transform !== transform) bars[i].style.transform = transform;
    if (outputs[i]) {
      const reading = valid ? sample.toFixed(1).replace('-','−')+(load?' %':reduction?' dB':' dBFS') : none;
      put(outputs[i],reading);
    }
  }
}
function recording(take) {
  const node = $('.quick .take');
  if (!node) return;
  const phase = take?.phase || 'idle';
  node.dataset.phase = phase;
  put(node.querySelector('strong'),(take ? take.bus+' · ' : '')+text(...phases[phase]));
  put(node.querySelector('time'),take?.time ?? '');
}
function levels(peaks) {
  for (const meter of meters) level(meter,peaks?.[meter.index]);
}
function clearMeters() {
  clearTimeout(expiry);
  levels(null);
}
function standby() {
  clearMeters();
  view = {mode:'idle',lang:view?.lang ?? 'zh',rows:[]};
  paint();
}
host.addEventListener('message',({data})=>{
  if (typeof data !== 'string') return;
  const packet = JSON.parse(data);
  if (packet.type === 'window') {
    native = packet;
    windowTools();
    notice(packet.error && text('未能调整窗口，请重试','Window change failed. Try again.'));
  } else if (packet.type === 'view') {
    if (!document.hidden) document.body.inert = false;
    const reset = view.mode !== packet.mode || view.run !== packet.run;
    const changed = view.revision !== packet.revision;
    if (reset || !pending?.panel || packet.panelResult !== undefined) {
      clearTimeout(waiting);
      if (editor) $('main').inert = false;
      if (packet.reveal==='busy') notice(text('请先在 Studio 完成当前编辑或关闭对话框。','Finish the current edit or close the dialog in Studio first.'));
      else if (packet.reveal==='stale') notice(text('定位请求已过期。请核对卡片，必要时重新绑定。','Request expired. Check the card and rebind if needed.'));
      else if (packet.reveal==='locked') notice(text('请先解锁控制。','Unlock the panel first.'));
      else if (packet.panelResult === false) notice(text('未应用更改，请检查重复项或重新绑定','Change declined. Check duplicates or rebind.'));
      if (packet.panelResult && pending?.bank) bank = pending.bank;
      waiting = pending = null;
    }
    if (!changed) return;
    if (reset) {
      bank = 'inputs';
      favorites.clear();
      notice();
      clearMeters();
    }
    if (packet.panel?.index >= 0) layout = packet.panel.index;
    view = packet;
    if (native?.compact && (!view.panel?.cards?.length || view.panel.editing)) host.postMessage('panel:expand');
    paint();
  } else if (packet.type === 'record' && !document.hidden && packet.revision === view.revision) {
    recording(packet.take);
  } else if (packet.type === 'meters' && !document.hidden && packet.revision === view.revision && meters.length) {
    levels(packet.peaks);
    clearTimeout(expiry);
    expiry = setTimeout(clearMeters,1250);
  }
});

function request(fields,nextBank) {
  if (waiting || view.mode === 'idle') return;
  notice();
  pending = {panel:fields.panel,bank:nextBank};
  if (editor) $('main').inert = true;
  // Show only confirmed state. A timeout never resends an operation.
  waiting = setTimeout(()=>{
    waiting = pending = null;
    standby();
    host.postMessage('ready');
  },1500);
  host.postMessage(JSON.stringify({...fields,revision:view.revision,time:Date.now()}));
}
$('#lock').addEventListener('click',()=>request({panel:'lock',value:!view.panel?.locked}));
$('#peer').addEventListener('click',()=>host.postMessage('panel:peer'));
$('#pin').addEventListener('click',()=>host.postMessage(native.pinned?'panel:unpin':'panel:pin'));
$('#compact').addEventListener('click',()=>host.postMessage(native.compact?'panel:expand':'panel:compact'));
$('nav').addEventListener('click',event=>{
  const next = event.target.closest('[data-bank]')?.dataset.bank;
  if (!next || waiting || view.panel?.locked || view.panel?.editing) return;
  if (next === 'panel') request({panel:'select',index:layout});
  else if (view.panel?.index >= 0) request({panel:'select',index:-1},next);
  else { bank = next; paint(); }
  window.scrollTo(0,0);
});
function change(el,destination) {
  if (!editor || waiting) return;
  const source = $('#source').value, kind = $('#kind').value;
  const cmd = el.dataset.edit;
  const old = Number(el.closest('li')?.dataset.pos);
  notice(editor.change(el,source,kind,destination));
  drawEditor();
  if (destination!==undefined) {
    $(`li[data-pos="${destination}"]`)?.scrollIntoView({block:'nearest'});
    return;
  }
  $('#source').value = source;
  $('#kind').value = kind;
  const pos = old + (cmd==='earlier'?-1:cmd==='later'?1:0);
  const scope = $(`li[data-pos="${pos}"]`) || document;
  const button = el.id ? $('#'+el.id) : scope.querySelector(`[data-edit="${cmd}"]`);
  (button && !button.disabled ? button : scope.querySelector('select')).focus();
}
// Only a handle from this editor can move a card. Carry no channel data
// outside this window and ignore external drops or a replaced draft.
function clearDrag() {
  $('#editor .dragging')?.classList.remove('dragging');
  $('#editor .drop')?.classList.remove('drop');
}
$('main').addEventListener('dragstart',event=>{
  if (!editor || waiting || !event.target.matches('.binding strong[draggable=true]')) return;
  event.dataTransfer.effectAllowed='move';
  event.dataTransfer.setData('text/plain','');
  event.target.closest('li').classList.add('dragging');
});
$('main').addEventListener('dragover',event=>{
  if (!editor || waiting || !$('#editor .dragging')) return;
  const target=event.target.closest('li[data-pos]');
  if (!target) return;
  event.preventDefault();
  if (!target.classList.contains('drop')) {
    $('#editor .drop')?.classList.remove('drop');
    target.classList.add('drop');
  }
});
$('main').addEventListener('drop',event=>{
  const from=$('#editor .dragging'), to=event.target.closest('li[data-pos]');
  clearDrag();
  if (!editor || waiting || !from || !to) return;
  event.preventDefault();
  change(from,Number(to.dataset.pos));
});
$('main').addEventListener('dragend',clearDrag);
$('#tools').addEventListener('click',event=>{
  const button = event.target.closest('button');
  if (!button || view.panel.locked) return;
  const {panel,layout} = button.dataset;
  if (layout) request({panel:'select',index:Number(layout)});
  else if (panel) request({panel,...(panel==='save'?editor.save():{})});
  else change(button);
});
$('main').addEventListener('input',event=>{
  if (!editor || waiting) return;
  if (event.target.dataset.edit==='short') {
    editor.change(event.target);
    event.target.setAttribute('aria-invalid',String(!validLook([event.target.value,'m'])));
    notice();
    editorStatus();
    return;
  }
  if (event.target.id!=='panel-search') return;
  const matches=editor.filter(event.target.value);
  $('#source').innerHTML=matches.source;
  $('#kind').innerHTML=matches.kinds;
  $('#source').disabled=$('#kind').disabled=matches.empty;
  $('[data-edit=add]').disabled=matches.disabled;
});
$('main').addEventListener('change',event=>{
  if (event.target.dataset.edit==='short') return;
  if (editor && (event.target.id==='source' || event.target.id==='kind')) {
    const options = editor.choose($('#source').value,$('#kind').value);
    if (event.target.id==='source') {
      $('#kind').innerHTML = options;
      $('[data-edit=add]').disabled = !editor.canAdd();
    }
    return;
  }
  if (event.target.dataset.edit || event.target.id==='flow') change(event.target);
});
// Direct gain entry: same clamp and request path as the ±1 dB buttons.
// Never write audio state locally; an unparsable or cancelled edit just
// restores the displayed value for the row's current gain.
const gainText = gain => gain <= -60 ? '-60' : db(gain).replace('−', '-');
function restoreGain(input) {
  const row = view?.rows?.find(entry => entry.id === input.closest('article')?.dataset.id);
  if (row) input.value = gainText(row.gain);
}
function commitGain(input) {
  if (input.dataset.gainSettled) return;
  input.dataset.gainSettled = '1';
  if (input.disabled || editor || waiting || view.mode === 'idle' || view.panel?.locked) return restoreGain(input);
  const id = input.closest('article')?.dataset.id;
  const row = view.rows.find(entry => entry.id === id);
  if (!row) return restoreGain(input);
  const parsed = String(input.value).trim().replace(',', '.').replace(/[−–]/g, '-')
    .replace(/\s*(dB|db)$/, '');
  const value = /^[+-]?(?:\d+\.?\d*|\.\d+)$/.test(parsed) ? Number(parsed) : NaN;
  if (!Number.isFinite(value)) return restoreGain(input);
  request({id, field: 'gain', value: Math.min(12, Math.max(-60, value))});
}
function cancelGain(input) {
  if (input.dataset.gainSettled) return;
  input.dataset.gainSettled = '1';
  restoreGain(input);
}
$('main').addEventListener('keydown', event => {
  if (!event.target.matches?.('[data-gain-entry]')) return;
  if (event.key === 'Enter') { event.preventDefault(); commitGain(event.target); event.target.blur(); }
  else if (event.key === 'Escape') { event.preventDefault(); cancelGain(event.target); event.target.blur(); }
});
$('main').addEventListener('focusout', event => {
  if (event.target.matches?.('[data-gain-entry]')) commitGain(event.target);
});
$('main').addEventListener('click',event=>{
  const button = event.target.closest('button');
  if (!button || button.disabled || view.panel?.locked || waiting || view.mode === 'idle') return;
  if (editor) return change(button);
  if (button.hasAttribute('data-locate')) {
    if (document.hidden || !button.isConnected) return;
    const {id,field}=button.closest('article').dataset;
    return request({panel:'locate',id,field});
  }
  const id = button.closest('article').dataset.id;
  const row = view.rows.find(entry=>entry.id===id);
  const command = button.dataset.cmd, mute = command==='mute';
  if (command === 'favorite') {
    if (!favorites.delete(id)) favorites.add(id);
    paint();
    return;
  }
  const value = mute ? !row.mute : Math.min(12,Math.max(-60,row.gain+(command==='up'?1:-1)));
  request({id,field:mute?'mute':'gain',value});
});
document.addEventListener('visibilitychange',()=>{
  if (document.hidden) {
    // The host drops replies while minimized. Forget the pending request,
    // keep the draft, then wait for a fresh snapshot before accepting input.
    document.body.inert = true;
    clearDrag();
    const take = $('.quick .take');
    if (take) {
      delete take.dataset.phase;
      take.replaceChildren(document.createElement('strong'),document.createElement('time'));
    }
    clearTimeout(waiting);
    waiting = pending = null;
    clearMeters();
  }
  else host.postMessage('ready');
});
standby();
host.postMessage('ready');
