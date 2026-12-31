// SPDX-License-Identifier: AGPL-3.0-only
import { channels, trace } from '../../packages/routes/mix.mjs';
import { configure, routingIssue } from '../../packages/routes/studio.mjs';
import { db, esc, icon, name, secondaryLabel, tag } from '../console/ui.mjs';
import { platform } from './host.mjs';
import { cleanMacros } from './macros.mjs';
import { command, endpointHints, panel as dialog } from './view.mjs';

const kinds = {i:'deviceGroup',a:'appGroup',l:'loopGroup',m:'mediaTitle',o:'outDevice'};
const words = text => text.normalize('NFKC').toLowerCase().trim().split(/\s+/);
const identity = key => key.replace(/^l:/,'o:');
const slot = (mix,id) => channels(mix).find(item=>item.id===id);
const source = entry => (entry.key.startsWith('l:') ? '↺ ' : '') + entry.title;
const info = (entry,t) => entry.hz && entry.channels ? `${entry.hz} Hz · ${entry.channels} ${t('channelsUnit')}` : '';

export function sanitizeCatalog(rows) {
  if (!Array.isArray(rows) || rows.length>4096) return null;
  const seen = new Set();
  const devices = [];
  for (const item of rows) {
    if (!item || typeof item.title !== 'string') return null;
    const {key,title,hz,channels,preferred} = item;
    if (typeof key !== 'string' || !/^(?:m:player|[ilo]:[a-f0-9]{64}|a:\d{1,10}:\d{1,20})$/.test(key) || seen.has(key)) return null;
    seen.add(key);
    const label = String(title ?? '').replace(/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu,' ').trim();
    if (!label) return null;
    devices.push({key,title:label.length>260 ? label.slice(0,245)+'…'+label.slice(-14) : label,
      preferred:preferred===true, hz:Number.isInteger(hz) && hz>0 ? hz : 0,
      channels:Number.isInteger(channels) && channels>0 ? channels : 0});
  }
  return devices;
}

// Rebuild only on explicit confirmation, against the latest mute/gain state.
// The returned model never owns device handles and never starts the engine.
export function reviewedDevice(mix,id,entry) {
  const update = item => item.id===id ? {...item,target:entry?.key || '',src:entry ? source(entry) : ''} : item;
  return configure(mix,mix.inputs.map(update),mix.buses.map(update));
}

// This operation is separate from configure(). It cannot assign an empty
// strip or switch application/loopback sources. Keep native rack order and
// the newest level and mute edits, including those made during preparation.
export function replaceHardware(mix,id,from,entry) {
  const item=slot(mix,id);
  const prefix=item?.kind==='input'?'i:':'o:';
  if (!item || mix.probe || !from || item.target!==from || !from.startsWith(prefix) ||
      !sanitizeCatalog([entry]) || !entry.key.startsWith(prefix) ||
      channels(mix).some(other=>other!==item && identity(other.target)===identity(entry.key))) return false;
  const controls=cleanMacros(mix);
  for (const button of controls) for (const binding of button.bindings)
    if (binding[0]===id) binding[1]=entry.key;
  Object.assign(item,{target:entry.key,src:entry.title});
  if (mix.macros) mix.macros=controls;
  return true;
}

export function reviewRows(mix,item,t) {
  const input = item.kind==='input';
  const lines = trace(mix).filter(p=>p.enabled && (input ? p.input : p.bus)===item);
  const keys = (mix.macros || []).filter(b=>b.bindings.some(([id])=>id===item.id)).map(b=>esc(b.key || b.title));
  const row = p => `<div class="device-route"><b>${tag(p.input)} → ${tag(p.bus)}</b>
    <span dir="auto">${name(input?p.bus:p.input,t)}</span><span>${db(p.gain)} dB</span>
    <em data-open="${p.open}">${t(p.open?'open':p.reason)}</em></div>`;
  return `<div class="device-state"><strong>${tag(item)} · ${name(item,t)}</strong>
    <b>${db(item.gain)} dB · ${t(item.mute?'deviceMuted':'deviceUnmuted')}</b></div>
    ${lines.map(row).join('')}${keys.length ? `<p>${t('macros')} · ${keys.join(' / ')}</p>` : ''}`;
}

export function devicePicker({model,state,panel,show,close,post,query,recorder,commit,stop,revision,changed,render}) {
  let page, pending;
  model.unavailable=new Set();
  const find = selector => panel.querySelector(selector);
  const valid = () => page && !model.live && !model.mix.probe &&
    (page.run ? model.inUse && state.phase==='running' && page.run===state.run : !model.inUse) &&
    slot(model.mix,page.id)?.target===page.from;
  const current = () => slot(model.mix,page.id);
  const chosen = () => page.devices.find(d=>d.key===page.to);
  const hot = () => page.run && page.scan && page.from && /^[io]:/.test(page.from) &&
    page.from.slice(0,2)===page.to.slice(0,2);
  const reconnect = () => page.from===page.to && hot() && model.unavailable.has(page.id);
  const allowed = () => valid() && !page.scanning && !page.failed && !page.readonly && !recorder.busy() &&
    (page.to!==page.from || reconnect()) && (!page.to || (chosen() && !page.used.has(identity(page.to))));
  function select(id) {
    const target = slot(model.mix,id)?.target;
    if (target === undefined) return;
    const used = new Map(channels(model.mix).filter(item=>item.id!==id && item.target).map(item=>[identity(item.target),item]));
    Object.assign(page,{id,from:target,to:target,filter:'',term:'',used});
  }
  function open(id) {
    if (panel.open || pending || model.live || model.mix.probe || (model.inUse && state.phase!=='running')) return;
    page = {run:model.inUse ? state.run : 0,devices:[],readonly:recorder.busy()};
    select(slot(model.mix,id)?.id || slot(model.mix,model.selected)?.id || 'in1');
    scan();
  }
  function scan() {
    if (!valid()) return close();
    if (page.scanning) return;
    page.scanning=true;
    const refresh = panel.open && panel.dataset.form==='pick-device';
    if (refresh) {
      summary();
      find('.device-message').textContent=model.t('scanning');
    } else show('scan',dialog(model.t('devices'),model.t,`<p role="status">${model.t('scanning')}</p>`));
    query((devices,scan)=>{
      if (!valid()) return close();
      page.scanning=false;
      page.scan=platform.name==='windows' && devices ? scan : 0;
      // Retain the DOM, focus and scroll on a no-change refresh.
      if (refresh && devices && !page.failed && JSON.stringify(devices)===JSON.stringify(page.devices)) {
        summary();
        return;
      }
      page.failed=!devices;
      page.devices=devices || [];
      draw(devices ? '' : 'scanError');
    });
  }
  const hint = () => model.t(page.scanning?'scanning':page.readonly?'deviceBusyRecording':page.run?'deviceLive':'deviceIdle');
  function filter(reset=true) {
    const terms = words(page.term);
    let count=0;
    for (const row of page.rows) {
      row.node.hidden = (page.filter && page.filter!==row.kind) || !terms.every(term=>row.search.includes(term));
      if (!row.node.hidden) ++count;
    }
    find('.device-none').hidden=!!count;
    if (reset) find('.device-list').scrollTop=0;
    for (const button of panel.querySelectorAll('[data-kind]'))
      button.setAttribute('aria-pressed',String(button.dataset.kind===page.filter));
  }
  function summary() {
    const {t}=model;
    const missing = page.to && !chosen();
    const label = !page.to ? t('unassigned') : missing ? t('missing') : source(chosen());
    const preview = find('.device-picked');
    preview.textContent=t(page.to===page.from?'currentDevice':'candidate')+' · '+label;
    preview.title=preview.textContent;
    find('[data-action=rescan-device]').disabled=page.scanning;
    const review=find('[data-action=review-device]');
    review.disabled=!allowed();
    review.lastChild.textContent=t(reconnect()?'reconnectPort':hot()?'swapCheck':'reviewDevice');
    const ordinary=find('[data-action=rebind-device]');
    ordinary.hidden=!hot() || reconnect() || page.from===page.to;
    ordinary.disabled=!allowed();
    find('.device-message').textContent=t(page.readonly?'deviceBusyRecording':hot()?'swapHint':page.run?'deviceLive':'deviceIdle');
    find('[data-action=unassign-device]').disabled=!page.to || page.readonly || page.failed;
  }
  function draw(error='') {
    const {mix,t}=model;
    const item=current(), input=item.kind==='input';
    const original=page.devices.find(d=>d.key===page.from);
    const missing=item.target && (!original || model.unavailable.has(item.id));
    const tabs = input ? ['i','a','l'] : ['o'];
    if (input && page.devices.some(d=>d.key==='m:player')) tabs.push('m');
    const groups = tabs.map(k=>page.devices.filter(d=>d.key[0]===k));
    const list=groups.flat();
    const {reference,hint:peer}=endpointHints(page.devices,t);
    const channel = entry => `<option value="${entry.id}" ${entry===item?'selected':''}>${tag(entry)} · ${name(entry,t)}</option>`;
    const bank = (key,entries)=>`<optgroup label="${t(key)}">${entries.map(channel).join('')}</optgroup>`;
    const tab = (kind,n) => `<button type="button" data-action="device-filter" data-kind="${kind}">
      ${t(kind ? kinds[kind] : 'allSources')} <small>${n}</small></button>`;
    const option = (d,i) => {
      const tip=peer(d);
      const here = page.from===d.key, used = page.used.get(identity(d.key));
      const metadata = [t(kinds[d.key[0]]),info(d,t)].filter(Boolean).join('　·　');
      return `<label class="device-option" data-current="${here}">
        <input name="device-choice" type="radio" value="${i}" ${page.to===d.key?'checked':''} ${used || page.readonly?'disabled':''}>
        <span class="device-label"><strong dir="auto">${esc(d.title)}</strong><small>${metadata}</small>${tip?'<small class="endpoint-peer">'+esc(tip)+'</small>':''}</span>
        <span class="device-badges">${here?`<b>${t('currentDevice')}</b>`:''}
        ${d.preferred?`<span>${t('preferred')}</span>`:''}${used?`<span>${t('selectedSlot')} ${tag(used)}</span>`:''}</span></label>`;
    };
    const title = icon(input?'mic':'monitor',20) + t(input?'chooseInput':'chooseOutput') + `<small>${platform.engine}</small>`;
    show('pick-device',dialog(title,t,`
      <div class="device-context">
        <label for="device-channel">${t('slotLabel')}</label>
        <select id="device-channel" aria-label="${t('chooseSlot')}">${bank('inputs',mix.inputs)}${bank('buses',mix.buses)}</select>
        <span class="device-now" data-missing="${!!missing}">${t('currentDevice')} · ${missing?t('missing')+' · ':''}<b dir="auto">${original?esc(source(original)):secondaryLabel(item,t)}</b></span>
      </div>
      <div class="device-search"><input id="device-search" type="text" autocomplete="off" spellcheck="false" maxlength="100"
        placeholder="${t('searchDevice')}" aria-label="${t('searchDevice')}" value="${esc(page.term)}">
        ${command('rescan-device','reset',t('refresh'))}</div>
      <div class="device-tabs">${input ? tab('',list.length)+tabs.map((kind,i)=>tab(kind,groups[i].length)).join('') :
        `<strong>${t('outDevice')} · ${list.length}</strong>`}
        ${platform.name==='windows'?`<button data-action="sound-settings" type="button">${icon('settings',14)} ${t('soundSettings')}</button>`:''}</div>
      ${input?'':reference}
      <div class="device-list" role="radiogroup" aria-label="${t('endpoint')}">
        ${list.map(option).join('')}<p class="device-none">${t(page.failed?'scanError':list.length?'noMatch':'emptyList')}</p>
      </div>
      <div class="device-picked" role="status"></div>
      <div class="device-message" role="status">${error?t(error):hint()}</div>`,
      command('unassign-device','minus',t('noSelection'),'class="push"')+
      command('rebind-device','stop',t('rebindStopped'),'hidden')+
      command('cancel-panel','close',t('cancel'))+
      command('review-device','next',t('reviewDevice'),'class="primary"')));
    page.rows = Array.from(panel.querySelectorAll('.device-option'),(node,i)=>({
      node,entry:list[i],kind:list[i].key[0],search:node.textContent.normalize('NFKC').toLowerCase()
    }));
    filter(false);
    summary();
    if (error) find('.device-message').textContent=t(error);
    find('#device-search').focus({preventScroll:true});
  }
  const snapshot = () => JSON.stringify(page.live ? [model.mix,state.alignment,state.hold] : model.mix);
  function review(ordinary=false) {
    if (!allowed() || (ordinary && reconnect())) return;
    page.live=!ordinary && !!hot();
    page.review=snapshot();
    page.ticket=0;
    if (page.live) {
      const output=current().kind!=='input';
      const slot=(output ? model.mix.buses : model.mix.inputs).indexOf(current())+1;
      page.reviewing=true;
      show('scan',dialog(model.t('devices'),model.t,`<p role="status">${model.t('swapChecking')}</p>`));
      post({action:'swapReview',run:page.run,scan:page.scan,revision:revision(),output,slot,from:page.from,to:page.to});
    } else showReview(false);
  }
  function showReview(live) {
    const {mix,t}=model;
    const item=current(), dest=chosen();
    const hold=state.hold?.slot && mix.inputs[state.hold.slot-1];
    const delay=state.alignment?.[mix.buses.indexOf(item)];
    const retained=`<p>${t('swapKeep')}</p>
      ${delay?`<p>${t('alignTitle')} · ${delay} ms</p>`:''}
      ${hold?`<p>${tag(hold)} · ${t(state.hold.label)}</p>`:''}
      <p class="warning">${t(item.kind==='input'?'swapMic':'swapOut')}</p>
      ${state.remoteLabel?`<p>${t('swapPhone')}</p>`:''}`;
    const extra = {a:'processInfo',l:'signalInfo',m:'mediaExplain',o:'outputInfo'}[page.to[0]];
    show('device-review',dialog(t(live?'swapCheck':'reviewDevice'),t,`
      <div class="device-diff"><span dir="auto">${secondaryLabel(item,t)}</span>${icon('next')}
        <strong dir="auto">${dest?esc(source(dest)):t('unassigned')}</strong></div>
      <h3>${t('devicePaths')}</h3>${reviewRows(mix,item,t)}
      ${live?retained:`<p>${t(item.pending && !item.target?'vmFirst':item.target?'deviceClear':'first')}</p>`}
      ${extra?`<p>${t(extra)}</p>`:''}
      ${live?'':`<p class="${page.run?'warning':''}">${t(page.run?'deviceStop':'deviceIdle')}</p>`}`,
      command('back-device','undo',t('back'),'class="push"')+
      command('cancel-panel','close',t('cancel'))+
      command('confirm-device','check',t(live?'swapConfirm':page.run?'stopToChange':'done'),'class="primary"')));
    find('[data-action=back-device]').focus();
  }
  function confirm() {
    if (!valid()) return close();
    if (!allowed() || page.review!==snapshot()) { cancelReview(); return draw('deviceChanged'); }
    if (page.ticket) {
      const {run,scan,ticket,id,from}=page;
      pending={run,scan,ticket,id,from,entry:chosen()};
      page.ticket=0;
      model.switching=id;
      close();
      render();
      post({action:'swapCommit',run,scan,ticket});
      return;
    }
    show('scan',dialog(model.t('devices'),model.t,`<p role="status">${model.t('scanning')}</p>`));
    if (page.run) {
      page.stopping=true;
      stop();
    } else verify();
  }
  // Only a successful stop for this exact run can reach the offline commit.
  // A tray stop, F8, driver fault, recording or stale reply never authorizes it.
  function ended(normal) {
    pending=null;
    model.switching='';
    model.unavailable.clear();
    model.portChanges?.clear();
    state.binding=0;
    state.swapError='';
    if (!page) return;
    if (!normal || !page.stopping || page.run!==state.run || recorder.busy()) return close();
    page.run=0;
    page.stopping=false;
    verify();
  }
  function verify() {
    const entry=chosen();
    query(devices=>{
      if (!valid()) return close();
      page.devices=devices || [];
      page.failed=!devices;
      if (!allowed() || JSON.stringify(chosen())!==JSON.stringify(entry) ||
          page.review!==snapshot()) return draw(devices?'deviceChanged':'scanError');
      const next=reviewedDevice(model.mix,page.id,entry);
      if (['feedbackLoop','duplicateDevice'].includes(routingIssue(next))) return draw('deviceChanged');
      commit(next,page.id);
    });
  }
  function handle(key,id,button) {
    if (key==='pick-device') { open(id); return true; }
    if (!page || !panel.open) return false;
    if (panel.dataset.form==='device-review') {
      if (key==='back-device') { cancelReview(); draw(); return true; }
      if (key==='confirm-device') { confirm(); return true; }
    }
    if (panel.dataset.form!=='pick-device') return false;
    switch (key) {
      case 'rescan-device': scan(); break;
      case 'sound-settings': post('sound-settings'); break;
      case 'device-filter': page.filter=button.dataset.kind; filter(); break;
      case 'unassign-device':
        page.to='';
        for (const field of panel.querySelectorAll('[name=device-choice]:checked')) field.checked=false;
        summary();
        break;
      case 'rebind-device': review(true); break;
      case 'review-device': review(); break;
      default: return false;
    }
    return true;
  }
  panel.addEventListener('change',({target})=>{
    if (!page || panel.dataset.form!=='pick-device') return;
    if (target.id==='device-channel') { select(target.value); draw(page.failed?'scanError':''); }
    if (target.name==='device-choice') {
      page.to=page.rows[target.value].entry.key;
      summary();
    }
  });
  panel.addEventListener('input',({target})=>{
    if (page && target.id==='device-search') { page.term=target.value; filter(); }
  });
  panel.addEventListener('keydown',event=>{
    if (!page || panel.dataset.form!=='pick-device' || event.isComposing) return;
    if (event.target.id==='device-search' && event.key==='ArrowDown') {
      event.preventDefault();
      find('.device-option:not([hidden]) input:enabled')?.focus();
    } else if (event.target.name==='device-choice' && event.key==='Enter') {
      event.preventDefault();
      event.target.click();
      review();
    }
  });
  function cancelReview() {
    if (!page?.ticket && !page?.reviewing) return;
    post({action:'swapCancel',run:page.run,scan:page.scan});
    page.ticket=0;
    page.reviewing=false;
  }
  function receive(data) {
    if (!model.inUse || model.mix.probe || data.run!==state.run) return;
    if (data.type==='portStatus') {
      if ((data.binding ?? 0)!==(state.binding ?? 0)) return;
      if (!Number.isInteger(data.unavailable) || data.unavailable<0 || data.unavailable>65535) return;
      model.unavailable=new Set(channels(model.mix).filter((item,i)=>
        data.unavailable & (1<<(i<model.mix.inputs.length?i:i-model.mix.inputs.length+8))).map(item=>item.id));
      if (page && !page.scanning && panel.dataset.form!=='scan') { cancelReview(); draw('deviceChanged'); }
      render();
      return;
    }
    if (data.type==='swapReview') {
      if (!page?.reviewing || page.scan!==data.scan || !valid()) return;
      page.reviewing=false;
      if (data.why!=='' || !Number.isSafeInteger(data.ticket) || data.ticket<=0 ||
          !allowed() || page.review!==snapshot()) return draw('deviceChanged');
      page.ticket=data.ticket;
      return showReview(true);
    }
    if (!pending || data.scan!==pending.scan || data.ticket!==pending.ticket || data.run!==pending.run) return;
    const {id,from,entry}=pending;
    pending=null;
    model.switching='';
    if (data.why!=='' || !replaceHardware(model.mix,id,from,entry)) {
      state.swapSlot=id;
      state.swapError=data.why==='rejected'?'swapRejected':
        ['deviceBusy','formatError','denied'].includes(data.why)?data.why:'swapUnavailable';
    } else {
      state.swapError='';
      state.binding=data.ticket;
      if (data.buffer) state.buffer=data.buffer;
      model.unavailable.delete(id);
      // Keep a per-strip identity outside the mix and its undo/scene copies.
      // Only a different endpoint breaks the binding. A reconnect keeps it.
      if (entry.key!==from) (model.portChanges ??= new Map()).set(id,Symbol());
      changed(id);
    }
    render();
  }
  return {handle,ended,receive,cancel(){ cancelReview(); page=null; }};
}
