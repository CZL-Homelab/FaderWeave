// SPDX-License-Identifier: AGPL-3.0-only
// Strip the invitation before rendering anything or making an API request.
// The invite and the approved session both live only in this page's memory.
function takeInvite() {
  const value = location.hash.slice(1);
  if (location.hash || location.search) history.replaceState(null,'',location.pathname);
  return /^[A-Za-z0-9_-]{32}$/.test(value) ? value : '';
}
let invite = takeInvite();

const $ = selector => document.querySelector(selector);
const body = document.body, grid = $('#channels');
let zh = navigator.language.toLowerCase().startsWith('zh');
const text = (chinese,english)=>zh ? chinese : english;
const copy = {
  appearance:['外观','Appearance'],
  pairTitle:['连接织声台','Pair with Studio'],
  pairHint:['给这台设备取个名字，方便在电脑上确认连接。','Name this device so you can recognize it on your computer.'],
  invite:['邀请码','Invitation code'],
  inviteHint:['扫描电脑上显示的二维码，或输入 32 位邀请码。','Scan the QR code in Studio or enter the 32-character invite.'],
  deviceName:['设备名称','Device name'], pair:['请求配对','Request pairing'],
  check:['核对配对码','Check the pairing code'],
  compare:['请确认电脑显示相同的六位数字，再在电脑上批准连接。','Approve this device in Studio only if both screens show the same six digits.'],
  waiting:['等待电脑确认','Waiting for approval'],
  inputs:['输入','Inputs'], outputs:['输出','Outputs'], favorites:['常用','Favorites'],
  empty:['把常用通道放在一起','Keep your channels together'],
  starHint:['点击输入或输出旁的星号，常用通道会保留到本次连接结束。','Star inputs or outputs to keep them here for this session.'],
  closed:['连接已结束','Disconnected'], again:['重新配对','Pair again'],
  source:['源代码 · AGPL-3.0','Source code · AGPL-3.0'],
  invalid:['请检查邀请码和设备名称。','Check the invitation and device name.'],
  denied:['邀请不可用，请在电脑上重新生成。','This invite is unavailable. Create a new one in Studio.'],
  limit:['配对请求过多，请稍后再试。','Too many pairing attempts. Wait a minute and try again.'],
  stale:['未收到最新状态，已清空控制面板。请在电脑上重新发起配对。','Studio stopped responding. The controls were cleared. Pair again from your computer.'],
  ended:['如需再次连接，请在电脑上生成新的邀请。','Create a new invite in Studio to connect again.'],
  conflict:['状态已变化，本次操作未执行。请核对最新设置。','Settings changed. The edit was not applied. Check the updated controls.'],
  locked:['已锁定','Locked'], lock:['锁定','Lock'], unlock:['解锁','Unlock'], leave:['断开连接','Disconnect'],
  mix:['本机混音','Live mix'], probe:['静音试运行','Silent test'],
  connecting:['正在连接…','Connecting…'], standby:['遥控器','Remote control'],
  secure:['请使用电脑提供的 HTTPS 地址。','Open the HTTPS address shown in Studio.']
};
const t = key => copy[key][zh ? 0 : 1];
const paths = {
  lock:'M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0v3m-4 4v3',
  unlock:'M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0m-4 7v3',
  leave:'M10 4H4v16h6m-1-8h12m-5-5 5 5-5 5',
  favorite:'M12 3l3 6 7 1-5 5 1 7-6-3-6 3 1-7-5-5 7-1z',
  mic:'M8 6a4 4 0 0 1 8 0v6a4 4 0 0 1-8 0zM5 11v1a7 7 0 0 0 14 0v-1M12 19v3m-4 0h8',
  phone:'M7 2h10v20H7zM11 18h2', tablet:'M3 5h18v14H3zM17 11v2',
  music:'M9 17V6l11-3v12M9 17c0 4-7 5-7 1.5S9 14 9 17m11-2c0 4-7 5-7 1.5S20 12 20 15',
  input:'M3 10v4m4.5-8v12M12 3v18m4.5-14v10M21 9v6',
  monitor:'M3 14v-2a9 9 0 1 1 18 0v2M3 14q0-2 2-2h2v8H5q-2 0-2-2zm18 0q0-2-2-2h-2v8h2q2 0 2-2z',
  mute:'M3 9h4l5-4v14l-5-4H3zM16 9l6 6m0-6-6 6',
  down:'M5 12h14', up:'M12 5v14M5 12h14'
};
// Only fixed local paths enter SVG. All remote text is assigned as textContent.
function icon(key,size=20) {
  const path = Object.hasOwn(paths,key) ? paths[key] : paths.input;
  return `<svg aria-hidden="true" viewBox="0 0 24 24" width="${size}" height="${size}"><path d="${path}"/></svg>`;
}
for (const el of document.querySelectorAll('[data-icon]')) el.innerHTML = icon(el.dataset.icon,27);
function language() {
  document.documentElement.lang = zh ? 'zh-Hans' : 'en';
  document.title = 'FaderWeave · ' + t('standby');
  for (const el of document.querySelectorAll('[data-copy]')) el.textContent = t(el.dataset.copy);
  $('#lang').textContent = text('EN','中');
  $('#lang').setAttribute('aria-label',text('English','简体中文'));
  $('#device-name').placeholder = text('例如，访谈手机','e.g. Interview phone');
  $('nav').setAttribute('aria-label',text('通道分组','Channel groups'));
  for (const key of ['lock','unlock','leave']) {
    const button = $('#'+key);
    button.setAttribute('aria-label',t(key));
    button.title = t(key);
    button.innerHTML = icon(key) + '<span>' + t(key) + '</span>';
  }
}

let session, reason = '', bank = 'inputs', locked = false;
const favorites = new Set();
const active = (row) => bank === 'favorites' ? favorites.has(row.id) : row.input === (bank === 'inputs');
const db = n => n <= -60 ? '−∞' : (n > 0 ? '+' : '') + n.toFixed(1).replace('-','−');

// Tap-to-type gain entry. The readout is a button; tapping swaps it for an
// input pre-filled from the raw gain ("-60" at the floor, never "−∞").
// Half-typed values never leave the page: Enter sends one request through
// sendControl(), Escape/blur restore the authoritative value. A sign toggle
// next to the editor flips the leading minus locally, because some numeric
// keyboards cannot type one.
let gainEditor = null;
function parseGain(raw) {
  const text = String(raw).trim().replace(/[\u2212\u2013]/g,'-').replace(/\s*(?:dB|db)$/,'');
  if (!/^[+-]?(?:\d+\.?\d*|\.\d+)$/.test(text)) return NaN;
  return Number(text);
}
function openGainEditor(cardEl,row) {
  if (gainEditor || locked || !fresh(session) || !session.view || session.edit || !row.writable) return;
  const readout = cardEl.querySelector('[data-gain]');
  const editor = cardEl.querySelector('[data-gain-editor]');
  const sign = cardEl.querySelector('[data-gain-sign]');
  if (!readout || !editor || !sign || readout.disabled || !editor.hidden) return;
  readout.hidden = true;
  editor.hidden = false;
  sign.hidden = false;
  sign.setAttribute('aria-pressed', String(row.gain < 0));
  editor.value = String(row.gain);
  editor.setAttribute('aria-label', row.label + ' · ' + text('增益','gain'));
  gainEditor = {card:cardEl, editor, readout, sign};
  editor.focus({preventScroll:true});
  if (typeof editor.select === 'function') editor.select();
}
function closeGainEditor(commit) {
  const state = gainEditor;
  if (!state) return;
  gainEditor = null;
  const {card:cardEl, editor, readout, sign} = state;
  editor.hidden = true;
  sign.hidden = true;
  readout.hidden = false;
  // Focus the readout before validating or sending, so commit and cancel
  // both land there and a blur re-entry sees gainEditor === null.
  readout.focus({preventScroll:true});
  if (!commit) return;
  const row = session?.view?.rows.find(entry=>entry.id===cardEl.dataset.row);
  const value = parseGain(editor.value);
  if (!Number.isFinite(value) || value < -60 || value > 12) {
    // Unparsable or out of range: restore the current value, never clamp
    // and never send a request.
    if (row) readout.querySelector('span').textContent = db(row.gain);
    return;
  }
  // Typed entry is an absolute set, not a ±1 dB step: 'gain-set'.
  if (row) sendControl(session,row,'gain-set',value);
}
// Local-only sign edit: flip the leading sign of the raw text ('7.5' ->
// '-7.5', '.5' -> '-.5', '' -> '-') and keep every digit and decimal point.
// This never validates, commits or sends; Enter still owns the single
// gain-set request, and focus stays in the editor.
function toggleGainSign(state) {
  const {editor, sign} = state;
  const negative = /^[-\u2212]/.test(editor.value);
  editor.value = negative ? editor.value.slice(1) : '-' + editor.value.replace(/^\+/,'');
  sign.setAttribute('aria-pressed', String(!negative));
  editor.focus({preventScroll:true});
}
function card() {
  const el = $('#card').content.firstElementChild.cloneNode(true);
  for (const button of el.querySelectorAll('button')) {
    const key = button.dataset.action;
    if (!key) continue; // The [data-gain] readout and [data-gain-sign] toggle are buttons, not actions.
    button.dataset.cmd = key;
    button.innerHTML = icon(key);
  }
  el.querySelector('[data-action=mute]').append(document.createElement('span'));
  const gain = el.querySelector('[data-gain]');
  gain.append(document.createElement('span'),document.createElement('small'));
  gain.lastChild.textContent = ' dB';
  const editor = el.querySelector('[data-gain-editor]');
  editor.addEventListener('keydown', event => {
    if (event.isComposing || event.keyCode === 229) return;
    if (event.key === 'Enter' || event.key === 'Escape') {
      event.preventDefault();
      event.stopPropagation();
      closeGainEditor(event.key === 'Enter');
    }
  });
  editor.addEventListener('blur', () => closeGainEditor(false));
  const sign = el.querySelector('[data-gain-sign]');
  // The toggle must not blur the editor: preventDefault on pointerdown keeps
  // focus in the input, and click still fires afterwards.
  sign.addEventListener('pointerdown', event => event.preventDefault());
  sign.addEventListener('click', () => {
    if (gainEditor && gainEditor.card === el) toggleGainSign(gainEditor);
  });
  return el;
}
function update(el,row,index) {
  const control = action => el.querySelector('[data-action='+action+']');
  el.dataset.id = el.dataset.row = row.id;
  el.dataset.role = row.role;
  el.classList.toggle('muted',row.mute);
  el.querySelector('.tile').innerHTML = icon(row.input ? row.role : 'monitor',22);
  el.querySelector('strong').textContent = row.label;
  el.querySelector('strong').title = row.label;
  const count = row.open + ' / ' + row.total + text(' 条路径已通',' paths open');
  el.querySelector('.copy small').textContent = row.tag + ' · ' + (row.writable ? count : text('只读','Read only'));
  const meter = el.querySelector('meter');
  meter.dataset.index = index;
  meter.setAttribute('aria-label',row.label + text(' · 峰值',' · Peak'));
  control('favorite').setAttribute('aria-pressed',String(favorites.has(row.id)));
  control('favorite').setAttribute('aria-label',row.label + ' · ' + t('favorites'));
  control('mute').setAttribute('aria-pressed',String(row.mute));
  control('mute').setAttribute('aria-label',row.label + ' · ' + (row.mute ? text('解除静音','Unmute') : text('静音','Mute')));
  control('mute').lastChild.textContent = row.mute ? text('已静音','Muted') : text('静音','Mute');
  control('down').setAttribute('aria-label',row.label + ' −1 dB');
  control('up').setAttribute('aria-label',row.label + ' +1 dB');
  const gain = el.querySelector('[data-gain]');
  gain.setAttribute('aria-label', row.label + ' · ' + text('增益','gain'));
  gain.querySelector('span').textContent = db(row.gain);
  const disabled = locked || !row.writable || !!session.edit;
  control('favorite').disabled = locked;
  control('mute').disabled = disabled;
  control('down').disabled = disabled || row.gain <= -60;
  control('up').disabled = disabled || row.gain >= 12;
  gain.disabled = disabled;
}
// Rebuild this small list only when the displayed bank or view changes.
// A steady level should not repaint the bar or update the accessibility tree.
let meters=[];
function levels(peaks) {
  for (const entry of meters) {
    const {meter,index}=entry;
    const peak = peaks?.[index] ?? null;
    if (entry.value===peak) continue;
    entry.value=peak;
    if (Number.isFinite(peak)) {
      meter.value = Math.min(6,Math.max(-60,peak));
      meter.setAttribute('aria-valuetext',db(peak)+' dB');
    } else {
      meter.removeAttribute('value');
      meter.setAttribute('aria-valuetext',text('暂无电平','No reading'));
    }
  }
}
function paint() {
  const view = session?.view;
  const pair = !view && !session?.token && body.dataset.state !== 'closed';
  const state = view ? locked ? 'locked' : 'ready' : pair ? 'pair' : session?.token ? 'pending' : 'closed';
  body.dataset.state = state;
  body.dataset.mode = view?.mode || '';
  $('#status').textContent = t(view ? locked ? 'locked' : view.mode :
    state === 'pending' ? 'waiting' : !pair ? 'closed' : session ? 'connecting' : 'standby');
  $('#welcome').hidden = !pair;
  $('#manual').hidden = !!invite;
  $('#invite').required = !invite;
  $('#pending').hidden = state !== 'pending';
  $('#ended').hidden = state !== 'closed';
  $('#leave').hidden = !session?.token;
  $('#lock').hidden = !view || locked;
  $('#unlock').hidden = !view || !locked;
  $('#lang').disabled = pair && !!session;
  $('#pair').disabled = $('#device-name').disabled = $('#invite').disabled = pair && !!session;
  $('#pair').textContent = t(pair && session ? 'connecting' : 'pair');
  for (const [key,show] of [['error',pair],['reason',state === 'closed'],['notice',!!view]]) {
    const area = $('#'+key);
    area.hidden = !show || !reason;
    area.textContent = area.hidden ? '' : t(reason);
  }
  $('nav').hidden = grid.hidden = $('#hint').hidden = !view;
  grid.setAttribute('aria-busy',String(!!session?.edit));
  $('#empty').hidden = true;
  if (!view) { gainEditor = null; meters=[]; grid.replaceChildren(); return; }
  $('#hint').textContent = locked ? text('控制已锁定，电平继续更新。','Controls locked · Meters active') :
    text('每次调节 1 dB · 输入表显示静音前电平','1 dB steps · Input meters are pre-mute');
  for (const button of document.querySelectorAll('[data-bank]')) {
    const key = button.dataset.bank;
    button.setAttribute('aria-pressed',String(key === bank));
    button.querySelector('b').textContent = view.rows.filter(row =>
      key === 'favorites' ? favorites.has(row.id) : row.input === (key === 'inputs')).length;
  }
  let n = 0;
  for (const [index,row] of view.rows.entries()) {
    if (!active(row)) continue;
    if (!grid.children[n]) grid.append(card());
    // Never reuse a focused or pressed button for a different channel.
    else if (grid.children[n].dataset.row !== row.id) {
      if (gainEditor?.card === grid.children[n]) gainEditor = null;
      grid.children[n].replaceWith(card());
    }
    update(grid.children[n++],row,index);
  }
  while (grid.children.length > n) grid.lastChild.remove();
  $('#empty').hidden = n !== 0;
  meters=Array.from(grid.querySelectorAll('meter'),meter=>({meter,index:Number(meter.dataset.index)}));
  levels(session.peaks);
}

// All traffic is same-origin. No redirects, cookies, persistent handles or retries.
function request(peer,route,body) {
  const headers = {};
  if (peer.token) headers.Authorization = 'Bearer ' + peer.token;
  if (body) headers['Content-Type'] = 'application/json';
  return fetch('/api/v1/'+route,{
    method:body ? 'POST' : 'GET', headers, body:body && JSON.stringify(body), redirect:'error',
    mode:'same-origin', cache:'no-store', credentials:'omit', referrerPolicy:'no-referrer',
    signal:route === 'leave' ? undefined : peer.controller.signal, keepalive:route === 'leave'
  });
}
const guard = ok => { if (!ok) throw Error('Invalid response'); };
const integer = n => Number.isSafeInteger(n) && n >= 0;
const fields = (value,keys) => value && Object.keys(value).length === keys.length &&
  keys.every(key=>Object.hasOwn(value,key));
const rowFields = ['id','input','tag','label','role','gain','mute','open','total','writable'];
function validView(data,previous) {
  const ids = new Set();
  guard(fields(data,['type','run','revision','mode','rows']));
  guard(integer(data.run) && data.run > 0 && integer(data.revision) && data.revision > 0);
  guard(['mix','probe'].includes(data.mode));
  guard(Array.isArray(data.rows) && data.rows.length > 0 && data.rows.length <= 16);
  for (const row of data.rows) {
    guard(fields(row,rowFields) && typeof row.id === 'string' && !ids.has(row.id));
    ids.add(row.id);
    guard([row.input,row.mute,row.writable].every(value=>typeof value === 'boolean'));
    guard((row.input ? /^in[1-8]$/ : /^bus\.[AB][1-8]$/).test(row.id));
    guard(row.tag === (row.input ? 'IN 0'+row.id.slice(2) : row.id.slice(4)));
    guard(typeof row.label === 'string' && row.label.length <= 80);
    guard(typeof row.role === 'string' && /^[a-zA-Z]{1,24}$/.test(row.role));
    guard(Number.isFinite(row.gain) && row.gain >= -60 && row.gain <= 12);
    guard(integer(row.open) && integer(row.total) && row.open <= row.total && row.total <= 8);
    // A wider desktop grant requires a new pairing, even after a reorder.
    if (previous && row.writable) guard(previous.rows.some(old=>old.id === row.id && old.writable));
  }
}
function disconnect(message='ended',pair=false) {
  const previous = session;
  session = null;
  if (previous) {
    previous.controller.abort();
    clearTimeout(previous.watch);
    clearTimeout(previous.meterExpiry);
    clearTimeout(previous.edit?.timeout);
    previous.token = previous.view = previous.peaks = previous.edit = null;
  }
  body.dataset.state = pair ? 'pair' : 'closed';
  $('#code').textContent = $('#device-name').value = $('#invite').value = invite = '';
  favorites.clear();
  bank = 'inputs';
  locked = false;
  reason = message;
  paint();
}
function pulse(peer) {
  clearTimeout(peer.watch);
  peer.expires = Date.now()+8000;
  peer.watch = setTimeout(()=>{ if (session === peer) disconnect('stale'); },8000);
}
function fresh(peer) {
  if (!peer || peer !== session) return false;
  // A suspended tab may wake with an expired timer and queued messages.
  if (Date.now() >= peer.expires) {
    disconnect('stale');
    return false;
  }
  return true;
}
function settle(peer) {
  const edit = peer.edit;
  if (!edit || !edit.answer || !edit.refreshed) return;
  if (edit.answer === 200 && peer.view.revision === edit.revision) return;
  clearTimeout(edit.timeout);
  peer.edit = null;
  reason = edit.answer === 409 ? 'conflict' : '';
  if (edit.focus) queueMicrotask(()=>{
    if (session === peer && document.activeElement === body && edit.focus.isConnected) {
      edit.focus.focus({preventScroll:true});
    }
  });
}
function packet(peer,data) {
  if (data.type === 'closed') { disconnect(); return; }
  if (data.type === 'view') {
    const old = peer.view;
    validView(data,old);
    if (old) guard(old.run === data.run && old.mode === data.mode && old.revision <= data.revision);
    else bank = data.rows.some(row=>row.input) ? 'inputs' : 'outputs';
    if (old?.revision !== data.revision) peer.peaks = null;
    peer.view = data;
    $('#code').textContent = '';
    if (peer.edit) peer.edit.refreshed = true;
    settle(peer);
    paint();
  } else if (data.type === 'meters') {
    guard(fields(data,['type','revision','peaks']) && integer(data.revision) && data.revision > 0);
    if (!peer.view || data.revision !== peer.view.revision) return;
    guard(Array.isArray(data.peaks) && data.peaks.length === peer.view.rows.length &&
      data.peaks.every(n=>n === null || Number.isFinite(n)));
    // Keep the connection watchdog active without painting a suspended tab.
    if (document.hidden) return pulse(peer);
    peer.peaks = data.peaks;
    levels(peer.peaks);
    clearTimeout(peer.meterExpiry);
    peer.meterExpiry = setTimeout(()=>{
      if (session === peer) { peer.peaks = null; levels(null); }
    },1350);
  } else guard(fields(data,['type']) && (data.type === 'ping' || (data.type === 'pending' && !peer.view)));
  pulse(peer);
}
async function stream(peer) {
  const response = await request(peer,'events');
  if (!fresh(peer)) return;
  if (response.status === 401 || response.status === 403) { disconnect(); return; }
  guard(response.ok && response.body);
  const reader = response.body.getReader(), decoder = new TextDecoder('utf-8',{fatal:true});
  let buffer = '';
  while (fresh(peer)) {
    const {done,value} = await reader.read();
    if (done || !fresh(peer)) break;
    const lines = (buffer + decoder.decode(value,{stream:true})).split('\n');
    buffer = lines.pop();
    guard(buffer.length <= 65536);
    for (const line of lines) {
      if (!fresh(peer)) return;
      guard(line.length <= 65536);
      if (line.trim()) packet(peer,JSON.parse(line));
    }
  }
  if (session === peer) disconnect('stale');
}
async function pair(event) {
  event.preventDefault();
  if (session) return;
  const name = $('#device-name').value.trim();
  const invitation = invite || $('#invite').value.trim();
  if (!isSecureContext || !/^[A-Za-z0-9_-]{32}$/.test(invitation) || !name || name.length > 32 ||
      /[\u0000-\u001f\u007f-\u009f\u061c\u200e\u200f\u202a-\u202e\u2066-\u2069]/u.test(name)) {
    reason = isSecureContext ? 'invalid' : 'secure';
    paint();
    return;
  }
  const peer = session = {controller:new AbortController(),seq:0};
  reason = '';
  pulse(peer);
  paint();
  try {
    const response = await request(peer,'pair',{invite:invitation,name});
    if (!fresh(peer)) return;
    if (response.status !== 201) {
      disconnect(response.status === 429 ? 'limit' : 'denied',true);
      return;
    }
    const result = await response.json();
    if (!fresh(peer)) return;
    guard(fields(result,['token','code']));
    const {token,code} = result;
    guard(typeof token === 'string' && /^[A-Za-z0-9_-]{43}$/.test(token));
    guard(typeof code === 'string' && /^\d{6}$/.test(code));
    peer.token = token;
    $('#code').textContent = code;
    $('#invite').value = $('#device-name').value = invite = '';
    pulse(peer);
    paint();
    return stream(peer).catch(()=>{ if (session === peer) disconnect('stale'); });
  } catch {
    if (session === peer) disconnect('stale');
  }
}

// HTTP acknowledgements and the authoritative event may arrive in either
// order. Never predict the gain or mute, replay a request, or queue taps.
// Steppers and typed gain entry share sendControl(): the guards, seq, run,
// revision, edit timeout and post-ack paint() apply to both, and a typed
// value is sent exactly as entered (validated by the caller, never clamped).
async function sendControl(peer,row,field,value) {
  if (!fresh(peer) || !peer.view || !row.writable || locked || peer.edit) return;
  const {run,revision} = peer.view;
  if (value === row[field]) return;
  const seq = ++peer.seq;
  const focus = grid.querySelector('button:focus-visible');
  const edit = peer.edit = {revision,focus,timeout:setTimeout(()=>{
    if (session === peer && peer.edit === edit) disconnect('stale');
  },8000)};
  reason = '';
  paint();
  try {
    const result = await request(peer,'control',{seq,run,revision,id:row.id,field,value});
    if (!fresh(peer)) return;
    if (result.status === 401 || result.status === 403) { disconnect(); return; }
    guard(result.status === 200 || result.status === 409);
    const ack = await result.json();
    if (!fresh(peer)) return;
    guard(fields(ack,['ok','seq']) && ack.ok === (result.status === 200) && ack.seq === seq);
    edit.answer = result.status;
    settle(peer);
    paint();
  } catch {
    if (session === peer) disconnect('stale');
  }
}

function control(peer,row,action) {
  if (action === 'mute') return sendControl(peer,row,'mute',!row.mute);
  return sendControl(peer,row,'gain',Math.min(12,Math.max(-60,row.gain+(action === 'up' ? 1 : -1))));
}

$('form').addEventListener('submit',pair);
$('#lang').onclick = () => { zh = !zh; language(); paint(); };
$('#lock').onclick = () => { if (fresh(session)) { locked = true; paint(); $('#unlock').focus(); } };
$('#unlock').onclick = () => { if (fresh(session)) { locked = false; paint(); $('#lock').focus(); } };
$('#leave').onclick = () => {
  if (session?.token) request(session,'leave',{}).catch(()=>{});
  disconnect();
};
$('#again').onclick = () => disconnect('',true);
$('nav').onclick = event => {
  const button = event.target.closest('[data-bank]');
  if (!button || !fresh(session) || !session.view) return;
  bank = button.dataset.bank;
  paint();
  window.scrollTo(0,0);
};
grid.onclick = event => {
  const gain = event.target.closest('[data-gain]');
  if (gain) {
    if (gain.disabled || !fresh(session) || !session.view) return;
    const cardEl = gain.closest('article');
    const row = cardEl && session.view.rows.find(entry=>entry.id===cardEl.dataset.row);
    if (row && active(row)) openGainEditor(cardEl,row);
    return;
  }
  const button = event.target.closest('[data-action]');
  if (!button || button.disabled || locked || !fresh(session) || !session.view) return;
  const id = button.closest('article').dataset.row;
  const row = session.view.rows.find(entry=>entry.id===id);
  if (!row || !active(row)) return;
  const action = button.dataset.action;
  if (action === 'favorite') {
    if (!favorites.delete(id)) favorites.add(id);
    paint();
  } else if (['mute','up','down'].includes(action)) control(session,row,action);
};
document.addEventListener('visibilitychange',()=>{
  if (!fresh(session)) return;
  if (document.hidden) {
    clearTimeout(session.meterExpiry);
    session.peaks = null;
    levels(null);
  }
});
window.addEventListener('pagehide',()=>disconnect());
window.addEventListener('hashchange',()=>{
  const next = takeInvite();
  if (!session && next) { disconnect('',true); invite = next; paint(); }
});
language();
paint();
