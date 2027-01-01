// SPDX-License-Identifier: AGPL-3.0-only
import { channels, faderPosition, faderDb, followSource, warnings } from '../../packages/routes/mix.mjs';
import { demoMix, demoLevels } from '../../packages/routes/demo.mjs';
import { translator } from './i18n.mjs';
import { btn, consoleMarkup, db, esc, icon, inspector, links, modalContent, name, navigation, side, toolbar } from './ui.mjs';
import { carryCanvas, graphMarkup, mountGraph } from './graph.mjs';
import { listen } from './live.mjs';
import { bindNumericEntries, refreshNumericEntries } from './numeric-entry.mjs';

const $ = selector => document.querySelector(selector);
const embedded = document.documentElement.dataset.mode === 'studio';
let live = document.documentElement.dataset.mode === 'hydra';
let studio, graphHistory;
let snapshot = structuredClone;
const model = {
  live, lang: 'zh', t: translator('zh'), view: 'mixer', mix: live ? null : demoMix(),
  selected: live ? null : 'in2', past: [], future: [], dirty: false,
  positions: new Map(), zoom: null, scroll: { x: 0, y: 0 }, motion: true
};
try {
  if (localStorage.getItem('fw.lang') === 'en') model.lang = 'en';
  model.motion = localStorage.getItem('fw.motion') !== 'off';
} catch { /* Preferences are optional. */ }

const modal = $('#modal');
let phase = { phase: 'connecting' };
let info, levels, unmount, modalKind, previewChange, generation, framePending;
let meterNodes = [], peakOutput;
const maxHistory = 40;
const readings = new Map();
const reviewBuses = new Set();
let alertMarkup = '';

// Keep four seconds of meter peaks in memory only. Never interpolate across
// reconnects, source changes or tab suspension.
function sampleHistory(now) {
  if (!levels) {
    readings.clear();
    return;
  }
  const bucket = Math.floor(now / 50);
  for (const [id, pair] of Object.entries(levels)) {
    const history = readings.get(id) ?? [];
    const peak = Math.max(pair.l, pair.r);
    if (history.at(-1)?.bucket === bucket) {
      history.at(-1).peak = Math.max(history.at(-1).peak, peak);
    } else history.push({ bucket, peak });
    while (history.length && history[0].bucket < bucket - 80) history.shift();
    readings.set(id, history);
  }
}

const chartX = Array.from({length:81}, (_,i)=>(3.2*i).toFixed(1));
function drawHistory(now) {
  const chart = $('.history');
  if (!chart) return;
  const history = readings.get(model.selected) ?? [];
  const origin = Math.floor(now / 50) - 80;
  let d = '', x;
  for (const {bucket,peak} of history) {
    const at = chartX[bucket - origin];
    if (at === undefined) continue;
    x ??= at;
    d += (d ? ' L' : 'M') + at + ' ' + (66 - (peak + 60) * 0.96).toFixed(1);
  }
  const line = chart.querySelector('.chart-line');
  if (line.getAttribute('d') === d) return;
  line.setAttribute('d', d);
  chart.querySelector('.chart-area').setAttribute('d', d ? d + ' L256 68 L' + x + ' 68 Z' : '');
}

function note() {
  const { mix, t } = model;
  const items = mix ? warnings(mix).filter(issue => issue.kind !== 'feedsChanged').map(issue => {
    const input = channels(mix).find(item => item.id === issue.id);
    return `<button class="warning" data-action="select" data-id="${issue.id}">${icon('alert',16)}<b>${name(input,t)}</b>${t(issue.kind)}</button>`;
  }) : [];
  if (mix && reviewBuses.size) {
    const labels = mix.buses.filter(bus => reviewBuses.has(bus.id)).map(bus => bus.label);
    items.push(`<div class="warning review-feeds">${icon('alert',16)}
      <span><b>${labels.join(' · ')}</b> ${t('feedsChanged')}</span>
      ${btn('matrix','matrix',t('matrix'),t('matrix'))}${btn('dismiss-feeds','close',t('close'))}</div>`);
  }
  if (mix && info?.audio === false) items.unshift(`<div class="warning">${icon('info',16)}${t('audioOff')}</div>`);
  const value = (studio?.notice() ?? '') + items.join('');
  if (alertMarkup !== value) {
    alertMarkup = value;
    $('#alerts').innerHTML = value;
  }
}

function renderFooter() {
  const { t, mix } = model;
  const stats = !info ? t('waiting') :
    [info.rate > 0 ? (info.rate / 1000) + ' kHz' : '', info.block > 0 ? info.block + ' smp' : '',
      'DSP ' + (info.dsp * 100).toFixed(1) + '%'].filter(Boolean).join('   ·   ');
  const status = live ? (mix ? 'Hydra ' + esc(mix.version) + '   ·   ' + stats : t('readOnly')) : t('monitorHint');
  $('footer').innerHTML = `<div>${studio && !live ? studio.footer() : icon(live ? 'spark' : 'info',15) + '<span>' + status + '</span>'}</div><div class="links">${links(t)}</div>`;
}

function refreshMeters() {
  framePending = false;
  if (document.hidden || !model.mix) return;
  for (const meter of meterNodes) {
    const pair = levels?.[meter.id];
    const muted = Boolean(pair?.muted);
    if (meter.muted !== muted) {
      meter.muted = muted;
      meter.el.classList.toggle('quiet', muted);
    }
    const l = pair?.l ?? null, r = pair?.r ?? null;
    if (meter.l !== l) {
      meter.l = l;
      meter.left.setProperty('--extent', (l === null ? 0 : faderPosition(l)*100) + '%');
    }
    if (meter.r !== r) {
      meter.r = r;
      meter.right.setProperty('--extent', (r === null ? 0 : faderPosition(r)*100) + '%');
    }
  }
  if (peakOutput) {
    const pair = levels?.[model.selected];
    const label = pair ? db(Math.max(pair.l, pair.r)) + ' dB' : '—';
    if (peakOutput.textContent !== label) peakOutput.textContent = label;
    drawHistory(performance.now());
  }
  if (model.view === 'graph') {
    // Graph redraws replace the lights. Never keep a detached graph alive.
    for (const light of document.querySelectorAll('.lights i')) {
      const pair = levels?.[light.dataset.input];
      const hidden = !pair || pair.muted || Math.max(pair.l,pair.r) <= -60 || info?.audio === false;
      if (light.hidden !== hidden) light.hidden = hidden;
    }
  }
}

function scheduleMeters() {
  if (framePending || document.hidden || (studio && document.getElementById('workflow')?.open)) return;
  framePending = true;
  requestAnimationFrame(refreshMeters);
}

function syncValues() {
  const { mix, t } = model;
  for (const item of channels(mix)) {
    const target = $(`[data-gain="${item.id}"]`);
    if (target) target.textContent = db(item.gain);
    const slider = $(`[data-field="fader"][data-id="${item.id}"]`);
    if (slider) {
      const pos = faderPosition(item.gain);
      slider.closest('.fader').style.setProperty('--pos', (pos * 100) + '%');
      slider.setAttribute('aria-valuetext', db(item.gain) + ' dB');
      slider.dataset.numericDb = String(item.gain);
      if (slider !== previewChange?.element) slider.value = Math.round(pos * 1000);
    }
  }
  for (const slider of document.querySelectorAll('.details input, .graph-workspace input[data-field="send"]')) {
    const { field, id } = slider.dataset;
    if (field === 'pan') {
      const value = mix.inputs.find(item => item.id === id).pan;
      if (slider !== previewChange?.element) slider.value = value;
      $('[data-pan]').textContent = side(value,t);
    } else {
      const edge = mix.edges.find(edge => edge.id === id);
      if (slider !== previewChange?.element) slider.value = edge.gain;
      for (const label of document.querySelectorAll(`[data-send="${id}"]`)) {
        label.textContent = edge.enabled ? db(edge.gain) + ' dB' : t('disconnected');
      }
    }
    slider.style.setProperty('--pos', ((+slider.value - +slider.min) / (+slider.max - +slider.min) * 100) + '%');
  }
  if (model.view === 'graph') {
    const gains = new Map(mix.edges.map(edge => [edge.id, edge.gain]));
    for (const text of document.querySelectorAll('[data-edge-gain]')) {
      const value = (text.dataset.caption || '') + db(gains.get(text.dataset.edgeGain)) + ' dB';
      if (text.textContent !== value) text.textContent = value;
    }
  }
  refreshNumericEntries(document);
}

function focusKey() {
  const current = document.activeElement;
  if (current?.id && current !== modal) return '#' + current.id;
  // A graph commit or a shortcut mute rebuilds the viewport. Keep the next
  // keyboard undo scoped to that canvas even when the focused card was deleted.
  if (graphHistory && current?.closest('.graph-workspace .viewport'))
    return '.graph-workspace .viewport';
  const d = current?.dataset;
  if (!d) return '';
  const action = d.action ? `[data-action="${d.action}"]` : d.field ? `[data-field="${d.field}"]` : d.node ? `[data-node="${d.node}"]` : '';
  if (!action) return '';
  const area = current.closest('dialog,aside,#surface,#views,#bar,#tools');
  const prefix = area ? (area.id ? '#' + area.id : area.tagName) + ' ' : '';
  return prefix + action + (d.id ? `[data-id="${d.id}"]` : '');
}

function forgetMeter(id) {
  readings.delete(id);
  if (levels) delete levels[id];
}

function render() {
  const { mix, view, lang } = model;
  const t = model.t = translator(lang, studio?.messages);
  if (model.unavailable?.size) model.unavailable.forEach(forgetMeter);
  studio?.syncDeck();
  document.documentElement.lang = lang === 'zh' ? 'zh-Hans' : 'en';
  const restore = focusKey();
  const scrollLeft = $('.desk')?.scrollLeft || 0;
  const tabScroll = $('.table-scroll');
  const tableOffset = [tabScroll?.scrollLeft || 0, tabScroll?.scrollTop || 0];
  const asideTop = $('aside')?.scrollTop || 0;
  unmount?.();
  unmount = null;
  const { views, tools } = navigation(model);
  $('#views').innerHTML = views;
  $('#tools').innerHTML = studio ? studio.tools() : tools;
  $('#bar').innerHTML = studio && !live ? studio.toolbar() : toolbar(model);
  if (studio && mix) {
    $('#bar .actions').insertAdjacentHTML('afterbegin', btn('details','mixer',t('inspect'),'',
      `aria-controls="channel-drawer" aria-expanded="${document.body.classList.contains('inspecting')}"`));
  }
  const workspace = $('#workspace');
  note();
  if (mix && channels(mix).length) {
    workspace.className = view;
    workspace.innerHTML = (view === 'mixer' ? consoleMarkup(model) : graphMarkup(model)) +
      `<aside id="channel-drawer"><h2>${t('inspect')}${live ? icon('lock',15) : icon('mixer',15)}
        ${studio ? btn('hide-details','close',t('close')) : ''}</h2><div class="inspector">${inspector(model)}</div></aside>`;
    if (view === 'graph') unmount = mountGraph(model, select, commitZoomPercent);
    else {
      $('.desk').scrollLeft = scrollLeft;
      for (const tick of document.querySelectorAll('[data-db]')) {
        tick.style.bottom = (100 * faderPosition(+tick.dataset.db)) + '%';
      }
    }
    $('aside').scrollTop = asideTop;
    syncValues();
    meterNodes = Array.from(workspace.querySelectorAll('.meter'), el=>({
      el, id:el.dataset.meter, left:el.children[0].style, right:el.children[1].style
    }));
    peakOutput = $('[data-peak]');
    if (!live && !studio) levels = demoLevels(mix, performance.now() / 1000);
    scheduleMeters();
  } else {
    workspace.className = 'empty';
    workspace.innerHTML = `<div>${icon(mix ? 'input' : 'link',36)}
      <h2>${t(mix ? 'noData' : phase.phase)}</h2>
      <p>${phase.why ? t(phase.why) : t('readOnly')}</p>${btn('help','help',t('help'),t('help'))}</div>`;
    if (modalKind === 'matrix') modal.close();
    meterNodes = [];
    peakOutput = null;
  }
  renderFooter();
  if (modal.open && modalKind === 'matrix') {
    modal.innerHTML = modalContent(model,modalKind);
    $('.table-scroll')?.scrollTo(...tableOffset);
  }
  bindNumericEntries(document);
  if (restore) $(restore)?.focus({ preventScroll: true });
}

function select(id) {
  if (!model.mix) return;
  model.selected = id;
  render();
  const el = $('.strip.selected');
  if (el) {
    const rect = el.getBoundingClientRect(), box = $('.desk').getBoundingClientRect();
    if (rect.left < box.left || rect.right > box.right) el.scrollIntoView({ block: 'nearest', inline: 'nearest' });
  }
}

function remember(previous) {
  model.past.push(previous);
  if (model.past.length > maxHistory) model.past.shift();
  model.future.length = 0;
}

function apply(action, deferCanvas = false, graph = false) {
  if (live) return;
  const previous = snapshot(model.mix);
  action();
  if ((graph && graphHistory?.mark(previous,model.mix)) || JSON.stringify(previous) !== JSON.stringify(model.mix))
    remember(previous);
  if (deferCanvas && studio) {
    model.dirty = studio.commit();
    studio.syncDeck();
    return;
  }
  finish();
}

function finish() {
  model.dirty = studio ? studio.commit() : JSON.stringify(model.mix) !== JSON.stringify(demoMix(model.mix.scene));
  render();
}

function historyButtons() {
  for (const [action,stack] of [['undo', model.past], ['redo', model.future]]) {
    const button = document.querySelector('[data-action="'+action+'"]');
    if (button) button.disabled = !stack.length;
  }
}

function travel(from, to, canvas = false) {
  if (live || !from.length) return;
  if (graphHistory && (previewChange || model.layoutBusy?.())) return;
  if (graphHistory?.travelLayout(from,to,canvas,model.refreshLayout)) {
    historyButtons();
    return;
  }
  if (canvas && graphHistory) {
    // Empty or exhausted canvas history cannot undo a microphone mute.
    if (graphHistory.travel(model,from,to,studio.canTravel)==='moved') finish();
    return;
  }
  if (studio && !studio.canTravel(from.at(-1))) return;
  graphHistory?.transfer(from.at(-1),model.mix);
  to.push(model.mix);
  model.mix = from.pop();
  finish();
}

function edit(slider, reset = false) {
  if (live || slider.disabled) return;
  const { id, field } = slider.dataset;
  const { mix } = model;
  const item = field === 'send' ? mix.edges.find(edge => edge.id === id) : channels(mix).find(channel => channel.id === id);
  const key = field === 'pan' ? 'pan' : 'gain';
  // A numeric entry carries the exact typed dB (the 0..1000 position is
  // lossy near the floor); consume it once, drags use the position.
  const exact = field === 'fader' && slider.dataset.numericExact !== undefined;
  const exactDb = exact ? Number(slider.dataset.numericExact) : NaN;
  if (exact) delete slider.dataset.numericExact;
  const value = reset ? 0 : exact ? exactDb :
    field === 'fader' ? faderDb(+slider.value / 1000) : +slider.value;
  if (exact && !Number.isFinite(value)) return;
  if (reset) {
    apply(() => { item[key] = value; });
    return;
  }
  previewChange ??= { element: slider, previous: snapshot(mix) };
  item[key] = value;
  studio?.update();
  syncValues();
}

document.addEventListener('input', event => {
  if (event.target.matches('input[data-field]')) edit(event.target);
});

document.addEventListener('change', event => {
  if (live) return;
  if (!studio && event.target.id === 'scene') apply(() => { model.mix = demoMix(event.target.value); });
  else if (previewChange) {
    const { previous } = previewChange;
    previewChange = null;
    if (JSON.stringify(previous) !== JSON.stringify(model.mix)) remember(previous);
    finish();
  }
});

document.addEventListener('dblclick', event => {
  if (event.target.matches('input[data-field]')) edit(event.target, true);
});

// Direct #zoom percent entry commits here, after graph.mjs has validated
// the integer percent (25..200, reject never clamp) and, for Enter with the
// unchanged value, mapped it to 100. This is the same model.zoom + render()
// path zoom('in')/zoom('out') take after computing their step; the steps
// themselves are unchanged. One accepted entry is one render.
function commitZoomPercent(percent) {
  model.zoom = percent / 100;
  render();
  $('#zoom')?.focus({ preventScroll: true });
}

function zoom(action) {
  if (action === 'arrange') model.positions.clear();
  model.zoom = action === 'fit' ? 'fit' : action === 'arrange' ? null :
    Math.min(2, Math.max(0.25, parseInt($('#zoom').textContent) / 100 + (action === 'in' ? 0.1 : -0.1)));
  render();
  if (action === 'fit' || action === 'arrange') $('.viewport')?.scrollTo(0,0);
}

document.addEventListener('click', event => {
  const el = event.target.closest('button[data-action]');
  if (!el || el.disabled) return;
  const { action, id } = el.dataset;
  if (studio?.action(action, id, el)) return;
  switch (action) {
    case 'lang':
      model.lang = model.lang === 'zh' ? 'en' : 'zh';
      try { localStorage.setItem('fw.lang', model.lang); } catch { /* optional */ }
      render();
      break;
    case 'mixer': case 'graph':
      model.view = action;
      render();
      break;
    case 'in': case 'out': case 'fit': case 'arrange': zoom(action); break;
    case 'motion':
      model.motion = !model.motion;
      try { localStorage.setItem('fw.motion', model.motion ? 'on' : 'off'); } catch { /* optional */ }
      render();
      break;
    case 'matrix': case 'help':
      modalKind = action;
      modal.innerHTML = modalContent(model, action);
      modal.showModal();
      break;
    case 'close': modal.close(); break;
    case 'dismiss-feeds':
      reviewBuses.clear();
      note();
      $('#bar [data-action="matrix"]')?.focus();
      break;
    case 'select': select(id); break;
    case 'reset': apply(() => { model.mix = demoMix(model.mix.scene); }); break;
    case 'undo': travel(model.past, model.future); break;
    case 'redo': travel(model.future, model.past); break;
    case 'mute': case 'solo': case 'route':
      apply(() => {
        const key = action === 'route' ? 'enabled' : action;
        const target = (action === 'route' ? model.mix.edges : channels(model.mix)).find(item => item.id === id);
        target[key] = !target[key];
      });
      break;
  }
});

document.addEventListener('keydown', event => {
  if (event.defaultPrevented || event.isComposing || document.querySelector('dialog[open]') ||
      event.target.closest('input,select,textarea,[contenteditable],.patch-menu') || event.altKey) return;
  if (event.ctrlKey || event.metaKey) {
    const canvas=studio && event.target.closest('.graph-workspace');
    const key=event.key.toLowerCase();
    if (live || (key!=='z' && !(canvas && key==='y' && !event.shiftKey))) return;
    event.preventDefault();
    if (canvas?.querySelector?.('.viewport[data-tool="hand"]')) return;
    if (event.shiftKey || key==='y') travel(model.future,model.past,canvas);
    else travel(model.past,model.future,canvas);
  } else if (event.key === '1' || event.key === '2') {
    model.view = event.key === '1' ? 'mixer' : 'graph';
    render();
  }
});

// Compare only values that affect structure. Faders and send levels can arrive
// at 25 Hz. They must not tear down the canvas or interrupt a node drag.
function structure(mix) {
  return JSON.stringify([
    mix.monitor, channels(mix).map(item => [item.id, item.mute, item.solo, item.listened, item.gain <= -60]),
    mix.edges.map(edge => [edge.id, edge.enabled, edge.gain <= -60, edge.gain === 0])
  ]);
}

function receive(event) {
  if (event.type === 'meters') {
    if (document.hidden) return;
    levels = event.levels;
    sampleHistory(performance.now());
    scheduleMeters();
  } else if (event.type === 'status') {
    info = event.info;
    note();
    renderFooter();
  } else if (event.type === 'link') {
    phase = event;
    generation = info = model.mix = model.selected = levels = null;
    reviewBuses.clear();
    readings.clear();
    model.positions.clear();
    render();
  } else if (event.type === 'snapshot') {
    if (generation !== event.generation) reviewBuses.clear();
    for (const id of reviewBuses) {
      if (!event.mix.buses.some(bus => bus.id === id)) reviewBuses.delete(id);
    }
    for (const id of event.mix.changedFeeds ?? []) reviewBuses.add(id);
    model.selected = generation === event.generation ? followSource(model.mix,event.mix,model.selected) : null;
    generation = event.generation;
    levels = null;
    readings.clear();
    model.positions.clear();
    model.mix = event.mix;
    render();
  } else if (event.type === 'mix' && event.generation === generation) {
    const rebuild = structure(model.mix) !== structure(event.mix) || (modal.open && modalKind === 'matrix');
    model.mix = event.mix;
    if (rebuild) render();
    else syncValues();
  }
}

function changeContext(mix, selected, observer = false, keepCanvas = false) {
  live = model.live = observer;
  phase = { phase: 'connecting' };
  generation = info = levels = previewChange = null;
  readings.clear();
  reviewBuses.clear();
  if (modal.open) modal.close();
  unmount?.();
  unmount = null;
  const canvas=keepCanvas ? carryCanvas(model,mix) : {positions:new Map(),zoom:null,scroll:{x:0,y:0}};
  Object.assign(model, { mix, selected, past: [], future: [], dirty: false, ...canvas });
}

if (embedded) {
  const { mountStudio, mixSnapshot, canvasHistory } = await import('../studio/studio.mjs');
  graphHistory = canvasHistory();
  snapshot = mixSnapshot;
  model.recordLayout = (layout,before,after,attach=false) => {
    if (attach) return graphHistory.attach(model.past.at(-1),layout,before,after);
    const entry = snapshot(model.mix);
    graphHistory.markLayout(entry,layout,before,after);
    remember(entry);
    historyButtons();
  };
  studio = mountStudio({ model, render, apply, receive, changeContext, editing:()=>Boolean(previewChange),
    bindingChanged(id) {
      previewChange=null;
      model.past.length=model.future.length=0;
      forgetMeter(id);
      if (modal.open && modalKind==='matrix') modal.close();
    }
  });
}
render();
if (live) listen(receive);
else if (!studio) {
  let timer;
  function demoClock() {
    clearInterval(timer);
    if (!document.hidden) timer = setInterval(()=>{
      const now = performance.now();
      levels = demoLevels(model.mix, now / 1000);
      sampleHistory(now);
      scheduleMeters();
    },65);
  }
  document.addEventListener('visibilitychange', demoClock);
  demoClock();
}
document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    readings.clear();
    levels = null;
  }
  else scheduleMeters();
});
