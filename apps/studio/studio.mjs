// SPDX-License-Identifier: AGPL-3.0-only
import { channels, inputGate } from '../../packages/routes/mix.mjs';
export { canvasHistory } from './canvas-history.mjs';
export { mixSnapshot } from '../../packages/routes/workflow.mjs';
import { cleanName, configure, limits, loadScene, plan, readScenes, routingIssue, saveScene, studioMix, targets, testMix } from '../../packages/routes/studio.mjs';
import { mountMacros } from './macros.mjs';
import { stripView, stripMessages } from './strip-view.mjs';
import { programmeMeter } from './programme.mjs';
import { globalShortcuts } from './shortcuts.mjs';
import { mountImport } from './import.mjs';
import { esc, tag } from '../console/ui.mjs';
import { desktopObserver } from './observer.mjs';
import { messages } from './messages.mjs';
import { desktopPanels } from './panel-owner.mjs';
import { interviewMix } from './interview.mjs';
import { mountRemote } from './remote.mjs';
import { recorderTransport } from './recorder.mjs';
import { createPlanReceiptQuery } from './plan-receipt.mjs';
import { workflowHost } from './workflow-host.mjs';
import { graphTools } from './graph-tools.mjs';
import { host } from './host.mjs';
import { devicePicker, sanitizeCatalog } from './devices.mjs';
import { mountMedia, mediaMessages } from './media.mjs';
import { mountSignals, signalMessages } from './signals.mjs';
import * as ui from './view.mjs';

const $ = selector => document.querySelector(selector);
const sceneKey = 'fw.studio.scenes.v1';
const serialize = mix => JSON.stringify(mix, (key,value) => key === 'src' ? undefined : value);
const textFiles = new Set(['/LICENSE','/LICENSES/GPL-3.0-only.txt','/LICENSES/WebView2.txt','/THIRD_PARTY_NOTICES.md']);

export function mountStudio({ model, render, receive, apply, changeContext, editing, bindingChanged }) {
  const post = data => host.postMessage(data);
  const observer = desktopObserver(post);
  const state = { title:'', phase:'idle', error:'', buffer:0, run:0, sync:0 };
  const deck = desktopPanels({model,state,post,apply,editing,take:run=>recorder.summary(run),locate(target,second) {
    const result=editor.locate(target);
    if (result==='located') post(second?'reveal-studio2':'reveal-studio');
    return result;
  }});
  let devices = [], scenes = [], previous, draft, focusSlot, waiting, scanning, secondClick;
  let revision = 0, queued, lastPlan, stale, limitedUntil = 0;
  const programme = programmeMeter({model,state,post,flush:()=>{ if (queued) sendMix(); return revision; }});
  const main = studioMix();
  let baseline = serialize(main);
  const panel = document.createElement('dialog');
  panel.id = 'studio-panel';
  panel.setAttribute('aria-labelledby', 'panel-title');
  document.body.append(panel);
  try { scenes = readScenes(localStorage.getItem(sceneKey)); } catch { /* Saving will report errors. */ }
  model.processing = (item,t)=>ui.processing(item,t,state.phase==='running' && !!item.target);
  model.patch = (source, target, {canvas=false}={}) => {
    if (model.live || !model.mix) return;
    const edge = model.mix.edges.find(e => e.sourceNode === source && e.destinationNode === target);
    // Cable gestures participate in scoped undo. Keep the toolbar toggle
    // in mixer history, alongside the other explicit routing controls.
    if (edge) apply(() => { edge.enabled = !edge.enabled; },false,canvas);
  };
  model.inUse = false;
  model.switching = '';
  changeContext(main, 'in1');

  const warning = key => {
    const area = $('#form-error');
    area.hidden = false;
    area.textContent = model.t(key);
    area.scrollIntoView({block:'nearest'});
  };
  function drawer(open) {
    document.body.classList.toggle('inspecting',open);
    const toggle = $('[data-action="details"]');
    toggle?.setAttribute('aria-expanded',String(open));
    if (open) $('[data-action="hide-details"]')?.focus();
    else toggle?.focus();
  }
  document.addEventListener('pointerdown', event => {
    if (document.body.classList.contains('inspecting') &&
        !event.target.closest('#channel-drawer,[data-action="details"],dialog')) {
      document.body.classList.remove('inspecting');
      $('[data-action="details"]')?.setAttribute('aria-expanded','false');
    }
  });
  function show(kind, body) {
    panel.dataset.form = kind;
    panel.innerHTML = body;
    secondClick = null;
    if (!panel.open) panel.showModal();
    panel.scrollTop = 0;
  }
  function close() {
    signals.clear();
    picker.cancel();
    macros.cancel();
    importer.cancel();
    waiting = draft = focusSlot = null;
    if (panel.open) panel.close();
    panel.replaceChildren();
  }
  const strips = model.strips = stripView({model,panel,show,close,render});
  const media = mountMedia({model,state,panel,show,close,post});
  const signals = mountSignals({model,state,panel,show,close,render,drawer,post,apply,editing,sendMix,workflow:id=>editor.open(id)});
  const globals = globalShortcuts({model,state,post,fire:button=>macros.fireGlobal(button),
    refresh() { macros.refresh(); render(); }});
  const macros = mountMacros({model,panel,apply,show,globals});
  // Read-only stem diagnostic snapshot over the private sendMix counters.
  // Never flushes: unlike the device-picker revision closure, calling
  // sendMix here would post a mix plan. `queued` is booleanized so the
  // recorder can only pass it to the diagnostic gate, not schedule work.
  // Active read-only plan-receipt query over the private sendMix
  // counters. Built from the same live revision/queued/state the
  // stem snapshot reads, but it posts only on an explicit query and
  // never flushes: it asks native whether a posted plan was applied.
  // Safety coverage mirrors the native genuine-plan rule: while a swap
  // is in flight, a port is unavailable or a hold gate is bound, no
  // cached receipt may be reported. `latest`/`pending` re-judge these
  // on every read; the explicit invalidate() calls below also cover
  // coverage that ends before the next read.
  const planReceipt = createPlanReceiptQuery({ post, current: () => ({
    inUse: model.inUse, phase: state.phase, run: state.run, revision,
    binding: state.binding ?? 0, queued: !!queued,
    switching: !!model.switching, unavailable: !!(model.unavailable?.size), hold: !!(model.holdKeys || state.hold) }) });
  const recorder = recorderTransport({model,state,post,changed:deck.record,
    stemSnapshot: () => ({ revision, queued: !!queued, binding: state.binding ?? 0 }), planReceipt});
  const picker = devicePicker({model,state,panel,show,close,post,recorder,query,commit:commitDevices,
    stop:()=>action('stop-engine'),render,revision:()=>{ if (queued) sendMix(); return revision; },
    changed(id) {
      // A successful swap changed the binding; any receipt for the old
      // binding is withdrawn even if the next read would re-judge it.
      planReceipt.invalidate();
      // A late drag, stale diagnostic or recall preview cannot restore an
      // old endpoint. Keep the current layout, controls, hold and alignment.
      bindingChanged(id);
      if (panel.open && panel.dataset.form==='signals') close();
      signals.rebound();
      remote.rebound(id);
      editor.levels(null);
      deck.meters(null);
      remote.meters(null);
      model.dirty=baseline!==serialize(model.mix);
      globals.sync();
    }});
  function openCard(id) {
    if (!deck.pick(id)) return false;
    post('open-deck');
    return true;
  }
  const legacy = workflowHost({model,apply,render,recorder,openCard});
  const canvas=graphTools({model,apply,recorder,openCard,action,drawer,render});
  model.graphTools=canvas.mount;
  const editor={...legacy,
    open:id=>(strips.classic?legacy:canvas).open(id),
    locate:target=>(strips.classic?legacy:canvas).locate(target)
  };
  const remote = mountRemote({model,panel,apply,show,post,state,render,editing});
  const importer = mountImport({model,panel,show,scan,accept(next,preset,effectsOnly) {
    if (effectsOnly) {
      close();
      apply(()=>{ model.mix=next; });
      return;
    }
    if (!preset) {
      close();
      apply(()=>{ model.mix.macros = next.macros; });
      return;
    }
    const selected = next.inputs.find(input=>input.gate ||
      next.edges.some(edge=>edge.sourceNode===input.id &&
        next.racks?.[edge.id]?.nodes.some(n=>n.kind==='gate' && !n.bypass)))?.id ?? 'in1';
    state.title = next.layout;
    state.error = '';
    changeContext(next,selected);
    model.dirty = true;
    close();
    render();
  }});
  panel.addEventListener('cancel', event => { event.preventDefault(); close(); });
  panel.addEventListener('input', event => {
    if (event.target.id === 'scene-title' && secondClick?.startsWith('overwrite')) {
      secondClick = null;
      $('[data-action="save-scene"]').innerHTML = ui.saveLabel(model.t);
    }
  });
  panel.addEventListener('keydown', event => {
    if (event.key !== 'Enter' || event.isComposing) return;
    const id = event.target.id;
    if (id === 'hydra-code' || id === 'hydra-port') action('connect-hydra');
    if (id === 'scene-title') action('save-scene');
  });
  panel.addEventListener('change', event => {
    if (draft && event.target.matches('.io-row select'))
      event.target.title=event.target.selectedOptions[0]?.textContent || '';
    if (event.target.dataset.size && draft && !draft.layout) {
      readDraft();
      const n = Number($('[data-size="inputs"]').value), m = Number($('[data-size="buses"]').value);
      const resized = studioMix(n,m);
      resized.inputs = resized.inputs.map((item,i) => draft.inputs[i] ?? item);
      resized.buses = resized.buses.map((item,i) => draft.buses[i] ?? item);
      draft = resized;
      const top = panel.scrollTop;
      show('devices', ui.devicePanel(draft, devices, model.t));
      panel.scrollTop = top;
      $('[data-size="' + event.target.dataset.size + '"]').focus({preventScroll:true});
    }
  });
  document.addEventListener('click', async event => {
    const link = event.target.closest('a');
    if (!link || !textFiles.has(link.getAttribute('href'))) return;
    event.preventDefault();
    const linkTitle = link.textContent;
    const path = link.getAttribute('href');
    show('text',ui.panel(esc(linkTitle),model.t,'<pre></pre>'));
    try {
      const result = await fetch(path, {redirect:'error'});
      if (!result.ok) throw Error();
      const text = await result.text();
      if (panel.open && panel.dataset.form === 'text') panel.querySelector('pre').textContent = text;
    } catch { if (panel.open && panel.dataset.form === 'text') warning('unavailableText'); }
  });

  const available = () => new Map(devices.map(device => [device.key, device.title]));
  function labelDevices(mix) {
    const titles = available();
    for (const item of channels(mix)) {
      const label = titles.get(item.target);
      item.src = !item.target ? '' : label ? (item.target.startsWith('l:') ? '↺ ' : '') + label : model.t('missing');
    }
  }
  function readDraft() {
    for (const item of channels(draft)) {
      const row = panel.querySelector('[data-slot="' + item.id + '"]');
      item.alias = cleanName(row.querySelector('input').value);
      item.target = row.querySelector('select').value;
    }
    labelDevices(draft);
  }
  function scan(next, id) {
    Object.assign(state,{ error:'', slot:'', detail:'' });
    focusSlot = id;
    show('scan', ui.panel(model.t('devices'),model.t,'<p>' + model.t('scanning') + '</p>'));
    query(next);
  }
  // A cancelled dialog cannot consume a later scan or lend its results to
  // another dialog. Keep only the newest request while one is in flight.
  function query(next) {
    waiting={next};
    requestCatalog();
  }
  function requestCatalog() {
    if (scanning || !waiting) return;
    scanning=waiting;
    post({action:'devices',...(model.inUse?{run:state.run}:{})});
  }
  function showDevices() {
    draft ??= structuredClone(model.mix);
    show('devices', ui.devicePanel(draft, devices, model.t));
    if (focusSlot) panel.querySelector('[data-slot="' + focusSlot + '"] select')?.focus();
  }
  function catalog(data,scan=0) {
    const request=scanning;
    scanning=null;
    if (!request || request!==waiting) return requestCatalog();
    waiting=null;
    if (!panel.open || model.live) return;
    const {next}=request;
    const items=sanitizeCatalog(data);
    for (const item of items ?? []) if (item.key==='m:player') item.title=model.t('mediaSource');
    if (typeof next==='function') return next(items,scan);
    if (model.inUse) return;
    if (!items) {
      close();
      state.error='initError';
      return render();
    }
    devices=items;
    if (next === 'import') return importer.catalog(devices);
    if (next === 'devices') return showDevices();
    labelDevices(model.mix);
    for (const old of [...model.past, ...model.future]) labelDevices(old);
    const issue = routingIssue(model.mix,available());
    render();
    if (next === 'scene') {
      close();
      if (issue === 'missingDevice') { state.error = issue; render(); }
    } else if (issue) {
      showDevices();
      warning(issue);
    } else show('confirm',ui.reviewPanel(model.mix,model.t));
  }
  function applyDevices() {
    readDraft();
    const next = configure(model.mix, draft.inputs, draft.buses);
    const issue = routingIssue(next,available());
    if (issue && !['needDevices','needSend'].includes(issue)) return warning(issue);
    const current = model.selected;
    const selection = channels(next).find(item => item.id === focusSlot || (!focusSlot && item.id === current));
    commitDevices(next,selection?.id ?? 'in1');
  }
  function commitDevices(next,id) {
    if (model.inUse || model.live || recorder.busy()) return;
    // A device rebind is a hard boundary. Undo must never restore old endpoint IDs.
    changeContext(next,id,false,true);
    model.dirty = baseline !== serialize(next);
    state.error = '';
    close();
    render();
  }

  function keep() {
    previous = {
      mix:model.mix, selected:model.selected, past:model.past, future:model.future, dirty:model.dirty,
      view:model.view, positions:model.positions, scroll:model.scroll, zoom:model.zoom
    };
  }
  function restore() {
    if (!previous) return;
    changeContext(previous.mix, previous.selected);
    Object.assign(model, previous);
    previous = null;
  }
  function begin(probe,interview = false) {
    if (recorder.busy()) return;
    if (model.inUse || model.live) return;
    if (!probe && (panel.dataset.form !== 'confirm' || !panel.open || routingIssue(model.mix, available()))) return;
    close();
    if (probe) {
      keep();
      const trial = interview ? interviewMix() : testMix(model.mix);
      changeContext(trial,interview ? 'in2' : trial.layout || trial.macros?.length ? model.selected : 'in1');
      if (interview) { model.view = 'graph'; model.zoom = 'fit'; }
    }
    model.inUse = true;
    planReceipt.invalidate();
    revision = limitedUntil = 0;
    if (!probe) { model.past.length = 0; model.future.length = 0; }
    Object.assign(state, { error:'', slot:'', detail:'', phase:'opening', sync:0, buffer:0, run:state.run + 1 });
    const config = plan(model.mix);
    lastPlan = JSON.stringify(config);
    post({action:'start', run:state.run, probe, zh:model.lang === 'zh', ...targets(model.mix), plan:config,
      ...(interview ? {rehearsal:true} : {})});
    render();
  }
  function sendMix() {
    if (queued) cancelAnimationFrame(queued);
    queued = null;
    if (!model.inUse || state.phase === 'closing') return;
    const patch = plan(model.mix);
    if (state.alignment?.some(Boolean)) patch.syncMs=[...state.alignment];
    const key = JSON.stringify(patch);
    if (lastPlan === key) return;
    lastPlan = key;
    programme.audition.invalidate();
    planReceipt.invalidate();
    post({action:'mix', run:state.run, revision:++revision, plan:patch});
  }
  function update() {
    // Coalesce slider movement, never a discrete mute, solo or routing action.
    if (model.inUse && !queued) queued = requestAnimationFrame(sendMix);
  }
  function ended(data = {}) {
    cancelAnimationFrame(queued);
    queued = null;
    clearTimeout(stale);
    signals.reset();
    media.reset();
    state.alignment=null;
    state.apps=null;
    state.appWaiting=false;
    signals.levels(null);
    if (panel.open && panel.dataset.form==='signals') close();
    recorder.ending();
    planReceipt.invalidate();
    editor.close();
    model.inUse = false;
    globals.reset();
    state.phase = 'idle';
    state.error = state.timeout ? 'shortcutTimeout' : data.why ?? '';
    state.timeout = false;
    state.detail = data.detail ? '0x' + (data.detail >>> 0).toString(16).toUpperCase().padStart(8,'0') : '';
    const slot = (data.output ? model.mix?.buses : model.mix?.inputs)?.[data.slot];
    state.slot = slot && state.error ? tag(slot) : '';
    receive({type:'meters', levels:null});
    if (panel.open && (data.why || panel.dataset.form === 'macros')) close();
    picker.ended(data.state==='stopped' && !data.why);
    if (model.mix?.probe) restore();
    render();
  }
  function advance(data) {
    if (data.run !== state.run || !model.inUse) return;
    if (data.state === 'failed' || data.state === 'stopped') return ended(data);
    if (state.phase === 'closing' && data.state !== 'closing') return;
    state.phase = data.state;
    state.buffer = data.buffer;
    globals.sync();
    macros.refresh();
    render();
  }
  function showMeterStatus() {
    const indicator = $('#limited'), sync = $('#sync-count');
    const quiet = limitedUntil < performance.now();
    if (indicator.hidden !== quiet) indicator.hidden = quiet;
    if (!quiet && indicator.textContent !== model.t('limiter')) indicator.textContent = model.t('limiter');
    if (sync.hidden !== !state.sync) sync.hidden = !state.sync;
    if (state.sync) {
      const text = model.t('sync') + ' ' + state.sync;
      if (sync.textContent !== text) sync.textContent = text;
    }
  }
  document.addEventListener('visibilitychange',()=>{
    if (!document.hidden && state.phase === 'running') {
      showMeterStatus();
      editor.levels(null);
    }
  });
  function meters(data) {
    if (data.run !== state.run || !model.inUse || state.phase !== 'running') return;
    if ((data.binding ?? 0)!==(state.binding ?? 0)) return;
    const levels = {};
    const items = channels(model.mix);
    for (const [i, item] of items.entries()) {
      if (model.unavailable.has(item.id)) continue;
      const [l,r,limited] = data.values[i];
      const muted = item.kind === 'input' ? inputGate(model.mix,item) !== 'open' : item.mute;
      const fullScale = Number.isSafeInteger(data.fullScale) ? !!(data.fullScale & (1<<i)) : undefined;
      // The compressor reading is live input-side state; null while the
      // compressor is off, reset or the reading is unavailable.
      const comp = item.kind === 'input' ? data.compressor?.[i] : null;
      levels[item.id] = { l,r,muted,fullScale,limited,
        reduction: comp?.[1] === true && Number.isFinite(comp[0]) ? comp[0] : null };
      if (limited) limitedUntil = performance.now() + 1200;
    }
    state.sync += data.resyncs;
    if (!document.hidden) {
      showMeterStatus();
      programme.check();
      receive({type:'meters',levels});
      editor.levels(levels,data.fxCompressor);
      signals.levels(levels,data.capture);
    }
    // A visible pad or phone can still watch a mix running in the tray.
    deck.meters(levels,data.workerLoad);
    remote.meters(levels);
    clearTimeout(stale);
    stale = setTimeout(() => {
      receive({type:'meters', levels:null});
      deck.meters(null);
      programme.expire();
      remote.meters(null);
      signals.levels(null);
      editor.levels(null);
    }, 1200);
  }
  function disconnect() {
    observer.disconnect();
    restore();
    render();
  }
  function connect() {
    const field = $('#hydra-code');
    const code = field.value.trim();
    const port = Number($('#hydra-port').value);
    if (!/^[a-z0-9]{4}[- ]?[a-z0-9]{4}$/i.test(code) || !Number.isInteger(port) || port < 1 || port > 65535) return warning('badCode');
    field.value = '';
    close();
    keep();
    changeContext(null,null,true);
    observer.connect({ code,port,emit:receive });
  }

  function write(list) {
    try {
      const raw=JSON.stringify(list);
      if (raw.length>1500000) throw Error('Scene capacity');
      localStorage.setItem(sceneKey,raw);
    }
    catch { warning('storageError'); return false; }
    scenes = list;
    return true;
  }
  function save() {
    const title = cleanName($('#scene-title').value);
    if (!title) return warning('invalidName');
    const existing = scenes.find(item => item.title === title);
    if (!existing && scenes.length >= limits.scenes) return warning('fullLibrary');
    if (existing && secondClick !== 'overwrite' + title) {
      secondClick = 'overwrite' + title;
      $('[data-action="save-scene"]').textContent = model.t('overwrite');
      return;
    }
    const saved = saveScene(model.mix, title);
    if (!write([saved,...scenes.filter(item => item !== existing)])) return;
    baseline = serialize(model.mix);
    state.title = title;
    model.dirty = false;
    close();
    render();
  }
  function recall(index) {
    if (model.dirty && secondClick !== 'recall' + index) {
      secondClick = 'recall' + index;
      return warning('discard');
    }
    const scene = scenes[index];
    const mix = scene ? loadScene(scene) : studioMix();
    state.title = scene?.title ?? '';
    state.error = '';
    baseline = serialize(mix);
    close();
    changeContext(mix,'in1');
    render();
    if (channels(mix).some(item => item.target)) scan('scene');
  }

  function action(key, id, button) {
    const { t, mix, inUse, live } = model;
    if (strips.handle(key,id,button)) return true;
    if (media.handle(key)) return true;
    if (picker.handle(key,id,button) || signals.handle(key,id,button) || remote.handle(key,id) || importer.handle(key,id) || macros.handle(key,id,button)) return true;
    switch (key) {
      case 'lang': post({action:'language',zh:model.lang !== 'zh'}); return false;
      case 'jump-bank': {
        const desk = $('.desk');
        if (!live && desk) {
          const bank = desk.querySelector(id === 'buses' ? '.buses' : '.inputs');
          desk.scrollLeft += bank.getBoundingClientRect().left - desk.getBoundingClientRect().left;
          bank.querySelector('[data-action="jump-bank"]')?.focus({preventScroll:true});
        }
        break;
      }
      case 'workflow': if (!live) editor.open(id); break;
      case 'panel-pick': openCard(id); break;
      case 'details': drawer(!document.body.classList.contains('inspecting')); break;
      case 'hide-details': drawer(false); break;
      case 'help': show('help',ui.helpPanel(model)); break;
      case 'cancel-panel': close(); break;
      case 'dismiss-studio': state.error = ''; state.swapError=''; render(); break;
      case 'stop-engine':
        if (inUse) {
          planReceipt.invalidate();
          state.phase = 'closing';
          globals.reset();
          post({action:'stop'});
          render();
        }
        break;
      case 'probe': begin(true); break;
      case 'rehearse': begin(true,true); break;
      case 'mic-sharing': programme.share(); break;
      case 'programme-toggle': programme.command(true); break;
      case 'programme-reset': programme.command(false); break;
      case 'audition-open': case 'audition-close': case 'audition-prepare': case 'audition-select':
        programme.audition.handle(key,button); break;
      case 'deck': if (!live) post('open-deck'); break;
      case 'run-audio': {
        if (inUse || live) break;
        const issue = routingIssue(mix);
        if (issue === 'needSend') { $('[data-action="matrix"]').click(); break; }
        scan(issue ? 'devices' : 'review');
        break;
      }
      case 'confirm-start': begin(false); break;
      case 'devices': if (!inUse && !live) scan('devices',id); break;
      case 'refresh-devices': readDraft(); scan('devices',focusSlot); break;
      case 'apply-devices': if (!inUse && !live) applyDevices(); break;
      case 'fx':
        if (!live) apply(() => {
          const item = channels(mix).find(entry => entry.id === id);
          const fx = button.dataset.fx;
          if (!item) return;
          if (item.kind === 'input') {
            if (['gate','highPass','compressor','mono'].includes(fx)) item[fx] = !item[fx];
          } else if (['mono','swap'].includes(fx)) {
            item[fx] = !item[fx];
            item[fx === 'mono' ? 'swap' : 'mono'] = false;
          }
        });
        break;
      case 'save': case 'scenes':
        if (!live && !mix.probe && !model.switching) {
          show('scenes', ui.scenePanel(scenes,state.title,t,inUse));
          if (key === 'save') $('#scene-title').select();
        }
        break;
      case 'save-scene': save(); break;
      case 'new-mix': if (!inUse && !live) recall(-1); break;
      case 'load-scene': if (!inUse && !live) recall(Number(button.dataset.index)); break;
      case 'delete-scene': {
        const index = Number(button.dataset.index);
        if (secondClick !== 'delete' + index) {
          secondClick = 'delete' + index;
          button.textContent = t('confirmDelete');
        } else if (write(scenes.filter((_,i) => i !== index))) {
          if (!scenes.some(item => item.title === state.title)) state.title = '';
          show('scenes',ui.scenePanel(scenes,state.title,t));
          render();
        }
        break;
      }
      case 'hydra': if (!live && !inUse) { show('hydra',ui.hydraPanel(t)); $('#hydra-code').focus(); } break;
      case 'connect-hydra': if (!live && !inUse) connect(); break;
      case 'leave-hydra': disconnect(); break;
      case 'reset': break;
      case 'route': if (!live) state.error = ''; return false;
      default: return false;
    }
    return true;
  }
  host.addEventListener('message', ({data}) => {
    if (typeof data === 'string' && data.startsWith('remote:')) {
      remote.receive(data.slice(7));
      return;
    }
    if (typeof data === 'string' && data.startsWith('control:')) {
      deck.receive(data.slice(8));
      return;
    }
    if (typeof data === 'string' && data.startsWith('control2:')) {
      deck.receive(data.slice(9),true);
      return;
    }
    switch (data.type) {
      case 'hold':
        // A hold gate applies a non-renderer safe plan natively; the
        // receipt for the ungated plan no longer describes the mix.
        planReceipt.invalidate();
        signals.receive(data); break;
      case 'application': case 'captureMute': case 'playback': signals.receive(data); break;
      case 'catalog': catalog(data.devices,data.run===state.run && Number.isSafeInteger(data.scan) && data.scan>0 ? data.scan : 0); break;
      case 'swapReview': picker.receive(data); break;
      case 'swapResult': case 'portStatus':
        // Swap completion (success or fault) and a changed unavailable
        // mask invalidate the native receipt; withdraw the cache here
        // so a same-identity return cannot revive it. A review alone
        // changes no plan and is left alone.
        planReceipt.invalidate();
        picker.receive(data); break;
      case 'scanFailed': catalog(null); break;
      case 'engine': advance(data); break;
      case 'hotkeys': globals.receive(data); break;
      case 'hotkey':
        // A dispatched hotkey applies a non-renderer safe plan natively
        // (and may repost via sendMix); withdraw the cache either way.
        planReceipt.invalidate();
        globals.receive(data); break;
      case 'shortcutTimeout': state.timeout = true; break;
      case 'media': media.receive(data); break;
      case 'record': recorder.receive(data); break;
      case 'planReceipt': recorder.receivePlanReceipt(data); break;
      case 'levels': meters(data); break;
      case 'programme': programme.receive(data); break;
      case 'audition': programme.audition.receive(data); break;
      case 'wire': if (model.live) observer.accept(data); break;
      case 'rejected':
        if (model.live) disconnect();
        close();
        ended({why:'rejected'});
        break;
    }
  });
  post('remote-listening');
  window.addEventListener('pagehide', () => {
    if (model.inUse) post({action:'stop'});
    observer.disconnect();
  });
  document.addEventListener('keydown', event => {
    if (event.ctrlKey && event.key.toLowerCase() === 's') {
      event.preventDefault();
      if (!document.querySelector('dialog[open]')) action('save');
    }
    if (event.key === 'Escape' && !document.querySelector('dialog[open]') && document.body.classList.contains('inspecting')) {
      drawer(false);
    }
    if (event.key === 'F8' && !event.repeat && !event.ctrlKey && !event.altKey && !event.shiftKey && !event.metaKey && model.inUse) {
      event.preventDefault();
      action('stop-engine');
    }
  });
  return {
    messages:{...messages,...signalMessages,...stripMessages,...mediaMessages}, action, update, canTravel:mix=>!model.switching && recorder.canTravel(mix) &&
      !mix.macros?.some(button=>model.holdKeys?.includes(button.key)),
    syncDeck() { strips.refresh(); media.routes(); signals.refresh(); deck.sync(); remote.sync(); editor.refresh(); recorder.refresh(); },
    commit() { sendMix(); globals.sync(); return baseline !== serialize(model.mix); },
    // Read-only diagnostic for review paths: query native for the
    // latest posted plan's apply receipt, or read the last matched
    // receipt. No UI, recording or audio control is attached.
    planReceiptDiagnostic: {
      query: () => recorder.queryPlanReceipt(),
      latest: () => recorder.planReceiptLatest()
    },
    // Read-only stem diagnostics over the same private owner state.
    // review/recheck stay snapshot-only; preflight/recheckApplied add
    // the mount-owned native receipt and never authorize a take.
    stemDiagnostic: {
      review: selection => recorder.reviewStemSelection(selection),
      recheck: (prior, selection) => recorder.recheckStemSelection(prior, selection),
      preflight: (review, selection) => recorder.preflightStemApplied(review, selection),
      recheckApplied: (prior, selection) => recorder.recheckStemApplied(prior, selection)
    },
    notice:() => ui.notice(model,state), tools:() => ui.tools(model,state),
    toolbar() { programme.sync(); return ui.toolbar(model,state); },
    footer:() => ui.footer(model,state)
  };
}
