// SPDX-License-Identifier: AGPL-3.0-only
import { channels, visitRoutes } from '../../packages/routes/mix.mjs';
import { tag } from '../console/ui.mjs';

// The auxiliary window is local to the host. Limit its view to assigned
// controls. No process or endpoint keys, source labels, scenes or macros.
export function projection(model,state,includeRoutes = true) {
  const {mix,lang,t} = model;
  const idle = {lang,mode:'idle',rows:[]};
  if (model.live || !model.inUse || !mix || state.phase !== 'running') return idle;
  const rows = channels(mix).filter(item=>item.target).map(item=>({
    id:item.id,tag:tag(item),input:item.kind==='input',label:item.alias || t(item.titleKey),role:item.role,
    gain:item.gain,mute:item.mute,open:0,total:0
  }));
  const view = {lang,mode:mix.probe ? 'probe' : 'mix',run:state.run,rows};
  if (includeRoutes) routeStats(mix,rows);
  return view;
}

function routeStats(mix,rows,send) {
  const byId = new Map(rows.map(row=>[row.id,row]));
  function count(row,open) {
    if (!row) return;
    ++row.total;
    if (open) ++row.open;
  }
  visitRoutes(mix,(edge,input,bus,reason)=>{
    send?.(edge,reason);
    if (!edge.enabled) return;
    count(byId.get(input.id),reason==='open');
    count(byId.get(bus.id),reason==='open');
  });
}

// Hold brief events across the rate limiter. Keep only the two deadlines
// for each visible warning card, and never infer overload from rounded dB.
function clipState(card,pair,now) {
  if (!pair || typeof pair.fullScale !== 'boolean' || typeof pair.limited !== 'boolean') {
    card.hit = card.limited = 0;
    return null;
  }
  if (pair.fullScale) card.hit = now + 1000;
  if (pair.limited) card.limited = now + 1000;
  return (card.hit > now ? 1 : 0) | (card.limited > now ? 2 : 0);
}

export function controlLink({model,state,post,apply,editing,panel,nextRevision,send = data=>post('deck:' + JSON.stringify(data))}) {
  let attached = false, revision = 0, published = '', lastMeter = -Infinity, rows = [];
  let binding, run, watched = [], previous, sentAt, lastTake, warnings = [];
  function record() {
    if (!attached || !panel || state.phase !== 'running' || state.run !== run) return;
    const take = panel.readTake();
    if (take === undefined) return;
    const snapshot = JSON.stringify(take);
    if (snapshot === lastTake) return;
    lastTake = snapshot;
    send({type:'record',revision,take});
  }
  // Owner-only identity. A replacement endpoint may have the exact same
  // label and controls. Invalidate old requests even before the next paint.
  const identity = ()=>JSON.stringify([state.binding,channels(model.mix).map(item=>
    [item.id,item.target,item.role,item.alias,item.pending])]);
  function sync(force = false,panelResult,reveal) {
    if (!attached) return;
    const view = projection(model,state,panel?.needsRoutes(state.run));
    const next = view.mode === 'idle' ? undefined : identity();
    const changed = binding !== next;
    const demand = panel ? panel.project(view,model.mix,changed,state,routeStats) : view.rows;
    const fingerprint = JSON.stringify(view);
    if (!force && !changed && published === fingerprint) return;
    if (changed || fingerprint !== published) revision=nextRevision ? nextRevision() : revision+1;
    published = fingerprint;
    binding = next;
    run = view.run;
    rows = view.rows;
    if (!watched.length) lastMeter = -Infinity;
    watched = demand;
    previous = undefined;
    if (panel) {
      const old = changed ? [] : warnings;
      warnings = watched.filter(card=>card.field==='clip').map(card=>
        old.find(entry=>entry.id===card.id) ?? {id:card.id});
      panel.demand(watched.length > 0,watched.some(card=>card.field==='load'),
        !view.panel?.editing && view.panel?.cards?.some(card=>card.field==='record'));
    }
    if (panelResult !== undefined) view.panelResult = panelResult;
    if (reveal) view.reveal = reveal;
    send({type:'view',revision,...view});
    lastTake = undefined;
    record();
  }
  function receive(message) {
    if (message === 'off') {
      attached = false;
      rows = watched = warnings = [];
      panel?.demand(true);
      published = '';
      return;
    }
    if (message === 'ready') {
      attached = true;
      // A replacement pad must not accept a delayed click from its predecessor.
      if (panel) published = '';
      sync(true);
      return;
    }
    if (!attached || message.length > 512 || (message.length>256 &&
        (!panel || !message.startsWith('{"panel":"save",')))) return;
    let request;
    try { request = JSON.parse(message); } catch { return; }
    const local = panel && typeof request?.panel === 'string';
    // Check the parsed operation too, including inputs with duplicate keys.
    if (message.length>256 && request?.panel!=='save') return;
    const locating=local && request.panel==='locate';
    if (!request || (!local && Object.keys(request).length !== 5) ||
        !Number.isSafeInteger(request.time) || Math.abs(Date.now()-request.time) > 1500 ||
        request.revision !== revision || editing() || model.live || !model.inUse ||
        state.phase !== 'running' || state.run !== run || !model.mix ||
        binding !== identity()) return sync(true,local ? false : undefined,locating ? 'stale' : undefined);
    if (locating) {
      const result=panel.reveal(request,model.mix);
      // Never replay a blocked jump once an edit or dialog closes.
      published='';
      return sync(true,result==='located',result);
    }
    if (local) return sync(true,panel.receive(request,model.mix));
    const row = rows.find(entry=>entry.id === request.id);
    const item = channels(model.mix).find(entry=>entry.id === request.id);
    const closed = request.id===model.switching || model.unavailable?.has(request.id);
    if (!row || !item?.target || (closed && !(request.field==='mute' && request.value===true)) ||
        ('gain' in row && row.gain !== item.gain) ||
        ('mute' in row && row.mute !== item.mute)) return sync(true);
    const {field,value} = request;
    const mute = field === 'mute' && typeof value === 'boolean' && value !== item.mute;
    const gain = field === 'gain' && Number.isFinite(value) && value >= -60 && value <= 12 &&
      (value === Math.max(-60,item.gain-1) || value === Math.min(12,item.gain+1)) && value !== item.gain;
    // 'gain-set' is the phone's typed absolute entry, distinct from the
    // ±1 dB 'gain' stepper. It passes the same range, staleness and
    // closed-row guards above. panel.allows only knows stored card
    // fields ('gain'), so authorize gain-set with the same 'gain'
    // permission; this adds no new permission.
    const gainSet = field === 'gain-set' && Number.isFinite(value) && value >= -60 && value <= 12 &&
      value !== item.gain;
    if ((!mute && !gain && !gainSet) || (panel && !panel.allows(model.mix,item.id,gainSet ? 'gain' : field))) return sync(true);
    apply(()=>{ if (mute) item.mute = value; else item.gain = value; });
    sync();
    return true;
  }
  function pick(id) {
    if (!panel || model.live || !model.inUse || state.phase !== 'running' || editing() ||
        !(channels(model.mix).some(item=>item.id===id && item.target) || panel.canPick(model.mix,state.run,id))) return false;
    if (attached) sync();
    if (!panel.pick(state.run,id)) return false;
    if (!attached) binding = identity();
    sync();
    return true;
  }
  function meters(levels,load) {
    if (!attached || !watched.length || state.run !== run || state.phase !== 'running') return;
    const now = performance.now();
    for (const entry of warnings) entry.value = clipState(entry,levels?.[entry.id],now);
    // Clearing stale data must not consume the next real sample's time slot.
    if (levels && now-lastMeter < 100) return;
    if (levels) lastMeter = now;
    let warning = 0;
    const peaks = watched.map(({id,field})=>{
      if (field==='load') return levels && Number.isFinite(load) && load>=0 && load<=100 ? load : null;
      if (field==='clip') return warnings[warning++].value;
      const pair = levels?.[id];
      if (field==='reduction') return Number.isFinite(pair?.reduction) ? pair.reduction : null;
      if (!Number.isFinite(pair?.l) || !Number.isFinite(pair?.r)) return null;
      return field==='stereo' ? [pair.l,pair.r] : Math.max(pair.l,pair.r);
    });
    // A heartbeat keeps a steady signal distinguishable from a stalled feed.
    if (panel && levels && previous && now-sentAt < 700 && peaks.every((p,i)=>
      p===previous[i] || (Array.isArray(p) && p[0]===previous[i]?.[0] && p[1]===previous[i]?.[1]))) return;
    previous = peaks;
    sentAt = now;
    send({type:'meters',revision,peaks});
  }
  return {sync,receive,meters,record,pick};
}
