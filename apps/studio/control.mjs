// SPDX-License-Identifier: AGPL-3.0-only
import { channels, visitRoutes } from '../../packages/routes/mix.mjs';
import { tag } from '../console/ui.mjs';

// The auxiliary window is local to the host. Limit its view to assigned
// controls. No process or endpoint keys, source labels, scenes or macros.
export function projection(model,state) {
  const {mix,lang,t} = model;
  const idle = {lang,mode:'idle',rows:[]};
  if (model.live || !model.inUse || !mix || state.phase !== 'running') return idle;
  const rows = channels(mix).filter(item=>item.target).map(item=>({
    id:item.id,tag:tag(item),input:item.kind==='input',label:item.alias || t(item.titleKey),role:item.role,
    gain:item.gain,mute:item.mute,open:0,total:0
  }));
  const byId = new Map(rows.map(row=>[row.id,row]));
  function count(row,open) {
    if (!row) return;
    ++row.total;
    if (open) ++row.open;
  }
  visitRoutes(mix,(edge,input,bus,reason)=>{
    if (!edge.enabled) return;
    count(byId.get(input.id),reason==='open');
    count(byId.get(bus.id),reason==='open');
  });
  return {lang,mode:mix.probe ? 'probe' : 'mix',run:state.run,rows};
}

export function controlLink({model,state,post,apply,editing,send = data=>post('deck:' + JSON.stringify(data))}) {
  let attached = false, revision = 0, published = '', lastMeter = -Infinity, rows = [];
  function sync(force = false) {
    if (!attached) return;
    const view = projection(model,state);
    const fingerprint = JSON.stringify(view);
    if (!force && published === fingerprint) return;
    if (fingerprint !== published) revision++;
    published = fingerprint;
    rows = view.rows;
    send({type:'view',revision,...view});
  }
  function receive(message) {
    if (message === 'off') {
      attached = false;
      rows = [];
      published = '';
      return;
    }
    if (message === 'ready') {
      attached = true;
      sync(true);
      return;
    }
    if (!attached || message.length > 256) return;
    let request;
    try { request = JSON.parse(message); } catch { return; }
    if (!request || Object.keys(request).length !== 5 ||
        !Number.isSafeInteger(request.time) || Math.abs(Date.now()-request.time) > 1500 ||
        request.revision !== revision || editing() || model.live || !model.inUse ||
        state.phase !== 'running') return sync(true);
    const row = rows.find(entry=>entry.id === request.id);
    const item = channels(model.mix).find(entry=>entry.id === request.id);
    if (!row || !item?.target || row.gain !== item.gain || row.mute !== item.mute) return sync(true);
    const {field,value} = request;
    const mute = field === 'mute' && typeof value === 'boolean' && value !== item.mute;
    const gain = field === 'gain' && Number.isFinite(value) && value >= -60 && value <= 12 &&
      (value === Math.max(-60,item.gain-1) || value === Math.min(12,item.gain+1)) && value !== item.gain;
    if (!mute && !gain) return sync(true);
    apply(()=>{ if (mute) item.mute = value; else item.gain = value; });
    sync();
    return true;
  }
  function meters(levels) {
    if (!attached || !rows.length) return;
    const now = performance.now();
    if (levels && now-lastMeter < 100) return;
    lastMeter = now;
    const peaks = rows.map(({id})=>{
      const pair = levels?.[id];
      return pair ? Math.max(pair.l,pair.r) : null;
    });
    send({type:'meters',revision,peaks});
  }
  return {sync,receive,meters};
}
