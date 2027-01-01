// SPDX-License-Identifier: AGPL-3.0-only
import { channels, faderPosition, hasSoloConflict, inputGate, trace } from '../../packages/routes/mix.mjs';

// Fixed paths, drawn on a 24 × 24 grid.
const paths = {
  cursor: 'M4 3l16 8-7 2 5 7-3 2-5-7-4 5z',
  hand: 'M6 13V6a1.6 1.6 0 0 1 3.2 0v5m0-5V3.6a1.7 1.7 0 0 1 3.4 0V11m0-6a1.7 1.7 0 0 1 3.4 0v6m0-4a1.7 1.7 0 0 1 3.4 0v7a8 8 0 0 1-8 8c-3 0-4.5-1.6-6-4l-3-5a1.7 1.7 0 0 1 2.7-2L7 13.5',
  pin: 'M14 3l7 7-3 1-4 4-1 5-9-9 5-1 4-4zM9 15l-6 6',
  palette: 'M12 2a10 10 0 1 0 0 20c2 0 3-1.5 2-3.5S14 15 16 15h2c3 0 4-2 4-4C22 6 17.5 2 12 2zM6.5 12h.7m.8-4h.7M12 6.5h.7M16 9h.7',
  deck: 'M3 4h18v16H3zM7 8v4m0 3v1m5-8v1m0 3v4m5-8v5m0 3h.1M5 12h4m1-3h4m1 4h4',
  phone: 'M7 2h10v20H7zM11 18h2',
  tablet: 'M3 5h18v14H3zM17 11v2',
  star: 'M12 2l3 6.3 7 1-5 5 1.1 7-6.1-3.4-6.1 3.4 1.1-7-5-5 7-1z',
  import: 'M12 3v12m-5-5 5 5 5-5M4 15v5h16v-5',
  play: 'M6 4l14 8-14 8z', stop: 'M5 5h14v14H5z',
  save: 'M4 4h13l3 3v13H4zM8 4v6h8V4M8 20v-6h8v6',
  settings: 'M5 3v5m0 5v8m7-18v10m0 5v3m7-18v3m0 5v10M2 8h6v5H2zM9 13h6v5H9zM16 6h6v5h-6z',
  cable: 'M6 2v5m5-5v5M3 7h11v3a5.5 5.5 0 0 1-11 0zM8.5 16c0 7 12 8 12 0v-5',
  trash: 'M3 6h18M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7m4-7v7',
  check: 'm5 12 4 4L19 6',
  pulse: 'M2 12h4l3-8 5 16 3-8h5',
  mixer: 'M5 3v5m0 6v7m7-18v10m0 6v2m7-18v3m0 6v9M2 8h6v6H2zM9 13h6v6H9zM16 6h6v6h-6z',
  graph: 'M3 3h6v6H3zM15 15h6v6h-6zM3 15h6v6H3zM9 6h2a4 4 0 0 1 4 4v4M9 18h6',
  mic: 'M8 6a4 4 0 0 1 8 0v6a4 4 0 0 1-8 0zM5 11v1a7 7 0 0 0 14 0v-1M12 19v3m-4 0h8',
  game: 'M8 6h8q4 0 5 6l1 5q0 5-5 1l-2-2H9l-2 2q-5 4-5-1l1-5q1-6 5-6ZM8 9v5m-2.5-2.5h5M15 12h.2m2.5-2.5h.2',
  music: 'M9 17V6l11-3v12M9 17c0 4-7 5-7 1.5S9 14 9 17m11-2c0 4-7 5-7 1.5S20 12 20 15',
  return: 'M20.5 10.5a8.5 8.5 0 0 1-8.5 8.6q-2 0-4-.9L3 20l1.6-5A8.5 8.5 0 1 1 20.5 10.5ZM8 11h.1m3.9 0h.1m3.9 0h.1',
  monitor: 'M3 14v-2a9 9 0 1 1 18 0v2M3 14q0-2 2-2h2v8H5q-2 0-2-2zm18 0q0-2-2-2h-2v8h2q2 0 2-2z',
  chat: 'M3 10v4m4.5-8v12M12 3v18m4.5-14v10M21 9v6',
  input: 'M4 7v10m5-14v18m5-14v10m5-7v4',
  physicalOutput: 'M5 3h14v18H5zM12 7h.1M15.5 14.5a3.5 3.5 0 1 1-7 0 3.5 3.5 0 1 1 7 0',
  virtualCaptureSink: 'M3 7h6v10H3zM9 12h12m-5-5 5 5-5 5',
  help: 'M22 12A10 10 0 1 1 2 12a10 10 0 0 1 20 0ZM8.8 9a3.2 3.2 0 1 1 4 3.1q-.8.3-.8 1.9m0 3h.1',
  close: 'M6 6l12 12M6 18 18 6',
  layers: 'm2 7 10-5 10 5-10 5zM2 12l10 5 10-5M2 17l10 5 10-5',
  down: 'm6 9 6 6 6-6', next: 'm9 6 6 6-6 6',
  undo: 'M9 5 3 11l6 6M3 11h11q7 0 7 8',
  redo: 'M15 5l6 6-6 6m6-6H10q-7 0-7 8',
  reset: 'M4 11a8 8 0 1 1 1 5m-1-5V5m0 6h6',
  matrix: 'M3 3h18v18H3zM3 9h18M3 15h18M9 3v18m6-18v18',
  mute: 'M3 9h4l5-4v14l-5-4H3zM16 9l6 6m0-6-6 6',
  alert: 'M10.4 4Q12 1 13.6 4l8 14q1 2.5-2 2.5H4.4Q1.4 20.5 2.4 18ZM12 9v4m0 3h.1',
  fit: 'M4 10V4h6m4 0h6v6m0 4v6h-6m-4 0H4v-6',
  plus: 'M12 5v14M5 12h14', minus: 'M5 12h14',
  arrange: 'M3 4h7v6H3zm0 10h7v6H3zm12-5h6v6h-6M10 7h2v10h-2m2-5h3',
  motion: 'm4 6 6 6-6 6m9-12 6 6-6 6',
  code: 'm7 6-6 6 6 6M17 6l6 6-6 6M14 4l-4 16',
  lock: 'M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0v3m-4 4v3',
  info: 'M22 12A10 10 0 1 1 2 12a10 10 0 0 1 20 0ZM12 11v6m0-10h.1',
  link: 'M9 15l6-6m-5 0 4-4a4 4 0 1 1 5 6l-3 3m-2 1-4 4a4 4 0 1 1-5-6l3-3',
  spark: 'M3 13h4l3-9 4 16 3-9h4'
};

export const icon = (key, size = 18) => `<svg aria-hidden="true" width="${size}" height="${size}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="${paths[key] || paths.input}"/></svg>`;
const entities = { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' };
export const esc = value => String(value).replace(/[&<>"']/g, c => entities[c]);
// Some imported output labels are a literal zero. Keep it in the editable
// scene but show the assigned endpoint instead of an ambiguous zero heading.
export const name = (item, t) => esc((item.local && item.kind!=='input' && item.alias==='0'?item.src:item.alias) || (item.local && item.titleKey
  ? t(item.titleKey) : item.role ? t(item.role) : item.name || item.id));
export const secondaryLabel = (item, t) => item.local
  ? (item.probeKey ? t(item.probeKey) : esc(item.src) || t(item.target ? 'unresolved' : 'unassigned'))
  : item.kind === 'input' ? esc(item.src) : t(item.kind);
export const role = item => item.role || item.kind;
export const tag = item => item.label || 'IN ' + item.id.slice(2).padStart(2, '0');
export const db = n => n <= -60 ? '−∞' : (n > 0 ? '+' : '') + n.toFixed(1).replace('-', '−');
export const side = (pan, t) => pan === 0 ? t('centre') : t(pan < 0 ? 'left' : 'right') + ' ' + Math.abs(pan);
export const btn = (action, glyph, title, label = '', attrs = '') =>
  `<button class="tool" type="button" data-action="${action}" title="${title}" aria-label="${title}" ${attrs}>${icon(glyph)}${label}</button>`;
export const pic = (item, size = 20) => `<span class="pic" data-role="${role(item)}">${icon(role(item), size)}</span>`;
export const meter = item => `<div class="meter" data-meter="${item.id}" aria-hidden="true"><i></i><i></i></div>`;

export function utilities(t, lang) {
  return `<button type="button" id="appearance" class="tool" title="${t('appearance')}" aria-label="${t('appearance')}" aria-haspopup="dialog">${icon('palette')}</button>
    <button class="lang" data-action="lang" title="${lang === 'zh' ? 'English' : '简体中文'}">${lang === 'zh' ? 'EN' : '中'}</button>
    ${btn('help', 'help', t('help'))}`;
}

export function navigation({ t, live, view, lang }) {
  const views = ['mixer', 'graph'].map(key => btn(key, key, t(key), t(key), `aria-pressed="${view === key}"`)).join('');
  const tools = `<button class="mode" data-action="help">${live ? icon('lock', 14) : '<i class="dot"></i>'}${live ? 'Hydra · ' + t('readOnly') : t('demo')}</button>` + utilities(t,lang);
  return { views, tools };
}

export function toolbar({ t, mix, live, past, future, dirty }) {
  const scene = live ? `<strong>${esc(mix?.scene || t('noScene'))}</strong>` :
    `<label class="scene">${icon('layers')}<select id="scene" aria-label="${t('scene')}">
      ${['call','share','solo'].map(key => `<option value="${key}" ${mix.scene === key ? 'selected' : ''}>${t(key)}</option>`).join('')}
    </select>${icon('down', 15)}</label>`;
  return `<div class="scene-line">${scene}${dirty ? `<i class="changed" title="${t('unsaved')}"></i>` : ''}
      <span class="hint">${live ? t('transport') : t('hint')}</span></div>
    <div class="actions">
      ${live ? '' : btn('undo', 'undo', t('undo'), '', past.length ? '' : 'disabled')
        + btn('redo', 'redo', t('redo'), '', future.length ? '' : 'disabled')
        + btn('reset', 'reset', t('reset'), '', dirty ? '' : 'disabled') + '<i class="separator"></i>'}
      ${btn('matrix', 'matrix', t('matrix'), t('matrix'), mix ? '' : 'disabled')}
    </div>`;
}

const endpointKind=item=>({i:'inputDevice',o:'outDevice',l:'loopDevice',a:'processDevice',m:'mediaTitle'})[item.target?.[0]];
export function deviceButton(item,{mix,t,live}) {
  if (!item.local || live || mix.probe) return '';
  const text=item.target ? secondaryLabel(item,t) : t('chooseDevice');
  return `<button type="button" class="assign" data-state="${item.target?'assigned':'empty'}"
    title="${tag(item)} · ${endpointKind(item)?t(endpointKind(item))+' · ':''}${text} · ${t('devices')}" aria-label="${tag(item)} · ${t('chooseDevice')} · ${text}"
    data-action="pick-device" data-id="${item.id}"><span dir="auto">${text}</span>${icon('down',13)}</button>`;
}

function strip(item, context, paths) {
  const { mix, t, live, selected } = context;
  const input = item.kind === 'input';
  const title = name(item, t);
  const secondary = secondaryLabel(item, t);
  const key = item.id;
  const state = input ? inputGate(mix, item) : item.mute ? 'busMuted' : item.gain <= -60 ? 'busOff' : 'open';
  const locked = live ? 'disabled' : '';
  const toggle = (action, txt, on) => `<button class="pad ${action}" data-action="${action}" data-id="${key}" aria-label="${title} · ${txt}" title="${txt}" aria-pressed="${on}" ${locked}>${action === 'mute' ? icon('mute', 15) : '<b>S</b>'}${txt}</button>`;
  const strips = live ? null : context.strips;
  const destinations = paths.filter(p => p.input === item && (!strips || strips.visible(p.bus.id)));
  const feeds = paths.filter(p => p.bus === item && p.open);
  return `<article class="strip ${key === selected ? 'selected' : ''}" data-id="${key}" data-role="${role(item)}" data-gate="${state}">
    <button class="strip-head" data-action="select" data-id="${key}" aria-pressed="${key === selected}" title="${title} · ${secondary}">
      <span class="identity">${pic(item)}<span class="tag">${tag(item)}</span></span>
      <strong dir="auto">${title}</strong>${item.local && !mix.probe ? '' : `<small dir="auto">${secondary || '—'}</small>`}
    </button>
    ${strips?.jump(key,title) ?? ''}
    ${deviceButton(item,context)}
    <div class="rack">
      <div class="fader">
        <div class="rail"><div class="fill"></div><div class="thumb"><i></i></div></div>
        <!-- The range encodes fader position 0..1000 (faderPosition/faderDb);
             data-numeric-format="fader" edits the dB value instead of the raw
             position. Locked (live) faders are disabled and get no editor. -->
        <input type="range" class="vertical" min="0" max="1000" step="1" value="${Math.round(faderPosition(item.gain) * 1000)}"
          data-numeric data-numeric-format="fader" data-field="fader" data-id="${key}" aria-label="${title} · ${t('gain')}" aria-valuetext="${db(item.gain)} dB" aria-orientation="vertical" ${locked}>
      </div>
      <div class="scale" aria-hidden="true">${[12,6,0,-6,-12,-18,-24,-36,-48,-60].map(n =>
        `<span data-db="${n}">${n === -60 ? '−∞' : n > 0 ? '+' + n : n}</span>`).join('')}</div>
      ${meter(item)}
    </div>
    <div class="reading"><output data-gain="${key}">${db(item.gain)}</output><small>dB</small></div>
    <div class="pads">${toggle('mute', t('mute'), item.mute)}${input ? toggle('solo', t('soloButton'), item.solo) : ''}</div>
    <div class="destinations">${input ? destinations.map(({bus, id, enabled, open}) =>
      `<button class="send-pad" data-role="${role(bus)}" data-action="route" data-id="${id}" aria-pressed="${enabled}"
        aria-label="${title} → ${bus.label}" title="${bus.label} · ${name(bus,t)}" ${locked}><i class="port ${open ? 'open' : ''}"></i>${bus.label}</button>`).join('')
      : `<button class="feed-count" data-action="select" data-id="${item.id}">${icon('link', 15)}${feeds.length} ${t('through')} ${icon('next', 13)}</button>`}</div>
  </article>`;
}

export function consoleMarkup(context) {
  const { mix, t } = context;
  const paths = trace(mix);
  const strips = context.live ? null : context.strips;
  const rows = bank => strips ? bank.filter(item=>strips.visible(item.id)) : bank;
  const inputs=rows(mix.inputs), buses=rows(mix.buses);
  const count = inputs.length + buses.length;
  const jump = key => mix.inputs[0]?.local && inputs.length && buses.length && count > 6 ?
    `<button type="button" data-action="jump-bank" data-id="${key}">${t(key)}${icon('next',13)}</button>` : '';
  const group = (key, items) => !items.length ? '' :
    `<section class="bank ${key}"><h2>${t(key)} <span>${String(items.length).padStart(2,'0')}</span>${jump(key === 'inputs' ? 'buses' : 'inputs')}</h2>
      <div class="bank-strips">${items.map(channel => strip(channel, context, paths)).join('')}</div></section>`;
  const dense = strips?.compact ? ' strip-compact' + (count>10?' strip-many':'') : '';
  const empty = count || !strips ? '' : btn('strip-layout','deck',t('stripTool'),t('stripEmpty')+' · '+t('stripTool'));
  return `<div class="desk${dense}" id="surface">${group('inputs',inputs)}${group('buses',buses)}${empty}</div>`;
}

function sendRow(path, input, t, live, strips) {
  const other = input ? path.bus : path.input;
  const title = name(other, t);
  const desc = name(path.input,t) + ' → ' + name(path.bus,t);
  return `<div class="send-row" data-role="${role(other)}" data-strip-send="${path.id}">
    <div class="send-title">
      <button data-action="select" data-id="${other.id}" title="${title}"><b>${tag(other)}</b><span dir="auto">${title}</span></button>
      ${strips?.jump(path.id,desc) ?? ''}
      <button class="toggle" data-action="route" data-id="${path.id}" aria-label="${desc}" aria-pressed="${path.enabled}" ${live ? 'disabled' : ''}><i></i></button>
    </div>
    <div class="level-line">
      <input type="range" data-numeric data-numeric-format="db" min="-60" max="12" step="0.5" value="${path.gain}" data-field="send" data-id="${path.id}" aria-label="${desc} · ${t('adjust')}" ${live || !path.enabled ? 'disabled' : ''}>
      <output data-send="${path.id}">${path.enabled ? db(path.gain) + ' dB' : t('disconnected')}</output>
    </div>
    ${strips?.summary(path.id) ?? ''}
    ${path.enabled && !path.open ? `<small class="reason">${t(path.reason)}</small>` : ''}
  </div>`;
}

export function inspector({ mix, selected, t, live, processing, strips }) {
  if (live) strips=null;
  const item = channels(mix).find(channel => channel.id === selected);
  if (!item && strips) return `<div class="no-selection">${t('stripEmpty')}${strips.button()}</div>`;
  if (!item) return `<div class="no-selection">${icon('info',26)}<strong>${t('unknown')}</strong><p>${t('noFocus')}</p></div>`;
  const input = item.kind === 'input';
  const paths = trace(mix).filter(p => (input ? p.input : p.bus) === item &&
    (!strips || strips.visible((input ? p.bus : p.input).id)));
  return `<div data-role="${role(item)}" class="details">
    <div class="detail-title">${pic(item, 24)}
      <div><span class="tag">${tag(item)}</span><strong dir="auto">${name(item,t)}</strong></div>
      <div class="peak"><span>${t('peak')}</span><output data-peak="${item.id}">—</output></div>
    </div>
    ${item.local && !live && endpointKind(item)?`<div class="endpoint-name">${t(endpointKind(item))} · <bdi>${secondaryLabel(item,t)}</bdi></div>`:''}
    <div class="history" aria-label="${t('history')}">
      <svg viewBox="0 0 256 68" preserveAspectRatio="none" aria-hidden="true">
        <defs><linearGradient id="area" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stop-color="currentColor" stop-opacity=".3"/><stop offset="1" stop-color="currentColor" stop-opacity=".025"/>
        </linearGradient></defs>
        <path class="chart-area" fill="url(#area)"/><path class="chart-line" fill="none" stroke="currentColor" stroke-width="1.6"/>
      </svg><div><span>−4 s</span><span>${t('history')}</span><span>${t('now')}</span></div>
    </div>
    ${input ? `<div class="pan">
      <label for="balance">${t('pan')} <output data-pan="${item.id}">${side(item.pan,t)}</output></label>
      <div><span>L</span><input id="balance" data-field="pan" data-id="${item.id}" type="range" data-numeric data-numeric-format="pan" min="-100" max="100" step="1" value="${item.pan}" ${live ? 'disabled' : ''}><span>R</span></div>
    </div>` : ''}
    ${item.local && processing ? processing(item, t) : ''}
    ${strips?.summary(item.id) ?? ''}
    <h3>${t(input ? 'outputTo' : 'feeds')}<span>${paths.filter(p => p.open).length} / ${paths.length}</span></h3>
    <div class="send-list">${paths.map(path => sendRow(path, input, t, live, strips)).join('') || `<small>${t('noLinks')}</small>`}</div>
    <section class="preview"><h3>${t('outputPreview')}${icon('spark',17)}</h3>${preview(mix,t,strips)}</section>
    ${hasSoloConflict(item) ? `<p class="warning">${t('mutedSolo')}</p>` : ''}
  </div>`;
}

function preview(mix, t, strips) {
  const paths = trace(mix);
  return mix.buses.filter(bus=>!strips || strips.visible(bus.id)).map(bus => {
    const full = paths.filter(p => p.bus === bus && p.open);
    const open = full.filter(p=>!strips || strips.visible(p.input.id));
    const hidden = full.length - open.length;
    return `<div class="summary" data-role="${role(bus)}">
      <button class="tag" data-action="select" data-id="${bus.id}">${bus.label}</button>
      <div>${open.map(({input}) => `<button data-action="select" data-id="${input.id}" data-role="${role(input)}" title="${name(input,t)}"><i class="dot"></i>${name(input,t)}</button>`).join('') || (hidden?'':`<small>${t('noSignals')}</small>`)}
        ${hidden?`<small>+${hidden} ${t('stripHidden')}</small>`:''}</div>
    </div>`;
  }).join('');
}

export function modalContent({ t, mix, live }, kind) {
  const title = `<div class="modal-title"><h2 id="modal-title">${t(kind)}</h2>${btn('close','close',t('close'))}</div>`;
  if (kind === 'matrix' && mix) {
    const paths = trace(mix);
    return title + `<p>${t('matrixHelp')} ${live ? '' : t('matrixEdit')}</p>
      <div class="table-scroll"><table><thead><tr><th>${t('inputs')}</th>
      ${mix.buses.map(bus => `<th data-role="${role(bus)}"><b>${bus.label}</b><br>${name(bus,t)}</th>`).join('')}</tr></thead>
      <tbody>${mix.inputs.map(input => `<tr><th>${name(input,t)}</th>${paths.filter(p => p.input === input).map(p =>
        `<td data-role="${role(p.bus)}"><button data-action="route" data-id="${p.id}" aria-label="${name(input,t)} → ${p.bus.label}" aria-pressed="${p.enabled}" title="${t(p.reason)}" ${live ? 'disabled' : ''}>${p.enabled ? db(p.gain) + ' dB' : '—'}${p.enabled && !p.open ? `<small>${t(p.reason)}</small>` : ''}</button></td>`).join('')}</tr>`).join('')}</tbody></table></div>`;
  }
  return title + `<h3>${t('controls')}</h3><p>${t(live ? 'helpLive' : 'helpDemo')}</p><p>${t('helpGraph')}</p>
    <p>${t('monitorHint')}</p><h3>${t('setup')}</h3><p>${t('helpSetup')}</p>
    <h3>${t('about')}</h3><p>${t('upstream')}</p>
    <div class="links">${links(t)} <a href="/LICENSE" target="_blank" rel="noreferrer">AGPL-3.0-only</a>
    <a href="/LICENSES/GPL-3.0-only.txt" target="_blank" rel="noreferrer">GPL-3.0-only</a></div>`;
}

export function links(t) {
  return `<a href="https://github.com/CZL-Homelab/FaderWeave" target="_blank" rel="noreferrer">${icon('code',16)}${t('source')}</a>
    <a href="/THIRD_PARTY_NOTICES.md" target="_blank" rel="noreferrer">${t('notices')}</a>`;
}
