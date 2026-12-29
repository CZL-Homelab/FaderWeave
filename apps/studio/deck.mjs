// SPDX-License-Identifier: AGPL-3.0-only
import { icon, db, esc } from '../console/ui.mjs';
import { host } from './host.mjs';

const $ = selector=>document.querySelector(selector);
let view, locked = false, bank = 'inputs', meters = [], expiry, waiting;
const favorites = new Set();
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

function paint() {
  const {mode,rows,lang} = view;
  const idle = mode === 'idle';
  const focused = document.activeElement;
  const focusId = focused.closest('article')?.dataset.id;
  const field = focused.dataset.cmd;
  const oldLevels = new Map(meters.map(({id,bar})=>[id,bar.style.transform]));
  const oldScroll = document.scrollingElement.scrollTop;
  document.documentElement.lang = lang === 'zh' ? 'zh-Hans' : 'en';
  document.body.dataset.mode = mode;
  document.body.classList.toggle('locked',locked);
  $('#phase').textContent = mode === 'probe' ? text('静音试运行','Silent test') :
    idle ? text('已停止','Stopped') : text('本机混音','Local mix');
  $('#lock').hidden = idle;
  $('#lock').setAttribute('aria-pressed',String(locked));
  $('#lock').innerHTML = icon('lock',16) + (locked ? text('解锁','Unlock') : text('锁定','Lock'));
  $('nav').hidden = idle;
  const banks = [
    ['inputs',text('输入','Inputs'),rows.filter(row=>row.input)],
    ['outputs',text('输出','Outputs'),rows.filter(row=>!row.input)],
    ['favorites',text('常用','Favorites'),rows.filter(row=>favorites.has(row.id))]
  ];
  $('nav').innerHTML = banks.map(([id,label,items])=>`<button data-bank="${id}" aria-pressed="${id===bank}">
    ${label} <span>${items.length}</span></button>`).join('');
  const active = banks.find(([id])=>id===bank)[2];
  $('main').innerHTML = idle ? `<section>${icon('deck',38)}<h1>${text('等待本机混音','Waiting for Studio')}</h1>
    <p>${text('在主窗口启动混音或采访演练，即可在这里控制静音和增益。','Start a mix or rehearsal in Studio to adjust mute and gain here.')}</p></section>` :
    active.map(rowCard).join('') || `<section>${icon('star',32)}<h1>${text('把常用通道放在一起','Group your controls')}</h1>
    <p>${text('在输入或输出通道旁点星号。停止混音后清空此列表。','Star an input or output. Favorites clear when mixing stops.')}</p></section>`;
  $('main').inert = locked;
  $('footer').textContent = idle ? text('仅限本机 · 未开放网络访问','Local only · No network access') :
    locked ? text('控制已锁定，电平仍在更新','Controls locked · Meters active') :
    text('每次调节 1 dB · 输入表显示静音前电平','1 dB steps · Input meters are pre-mute');
  meters = [...document.querySelectorAll('article')].map(article=>{
    const id = article.dataset.id;
    const bar = article.querySelector('.level i');
    bar.style.transform = oldLevels.get(id) || 'scaleX(0)';
    return {id,bar,index:rows.findIndex(row=>row.id===id)};
  });
  if (field && focusId) $(`[data-id="${focusId}"] [data-cmd="${field}"]`)?.focus({preventScroll:true});
  if (focused.dataset.bank) $('nav [aria-pressed=true]')?.focus({preventScroll:true});
  document.scrollingElement.scrollTop = oldScroll;
}
function levels(peaks) {
  for (const {bar,index} of meters) {
    const peak = peaks?.[index];
    const scale = Number.isFinite(peak) ? Math.min(1,Math.max(0,(peak+60)/66)) : 0;
    const transform = 'scaleX('+Number(scale.toFixed(3))+')';
    if (bar.style.transform !== transform) bar.style.transform = transform;
  }
}
function standby() {
  view = {mode:'idle',lang:view?.lang ?? 'zh',rows:[]};
  paint();
}
host.addEventListener('message',({data})=>{
  if (typeof data !== 'string') return;
  const packet = JSON.parse(data);
  if (packet.type === 'view') {
    clearTimeout(waiting);
    waiting = null;
    if (view?.revision === packet.revision) return;
    if (view?.mode !== packet.mode || view.run !== packet.run) {
      bank = 'inputs';
      favorites.clear();
      locked = false;
      levels(null);
      clearTimeout(expiry);
    }
    view = packet;
    paint();
  } else if (packet.type === 'meters' && !document.hidden && packet.revision === view?.revision) {
    levels(packet.peaks);
    clearTimeout(expiry);
    expiry = setTimeout(()=>levels(null),1250);
  }
});
$('#lock').addEventListener('click',()=>{ locked = !locked; paint(); });
$('nav').addEventListener('click',event=>{
  const button = event.target.closest('[data-bank]');
  if (!button) return;
  bank = button.dataset.bank;
  paint();
  window.scrollTo(0,0);
});
$('main').addEventListener('click',event=>{
  const button = event.target.closest('[data-cmd]');
  if (!button || button.disabled || locked || waiting || view.mode === 'idle') return;
  const id = button.closest('article').dataset.id;
  const row = view.rows.find(entry=>entry.id===id);
  const command = button.dataset.cmd, mute = command==='mute';
  if (command === 'favorite') {
    if (!favorites.delete(id)) favorites.add(id);
    paint();
    return;
  }
  const value = mute ? !row.mute : Math.min(12,Math.max(-60,row.gain+(command==='up'?1:-1)));
  // Show only confirmed state. A timeout never resends an operation.
  waiting = setTimeout(()=>{ standby(); host.postMessage('ready'); },1500);
  host.postMessage(JSON.stringify({revision:view.revision,time:Date.now(),id,field:mute?'mute':'gain',value}));
});
document.addEventListener('visibilitychange',()=>{
  if (document.hidden) {
    clearTimeout(expiry);
    levels(null);
  }
  else host.postMessage('ready');
});
standby();
host.postMessage('ready');
