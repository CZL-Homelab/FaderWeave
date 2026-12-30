// SPDX-License-Identifier: AGPL-3.0-only
import { processorId } from '../../packages/routes/workflow.mjs';
import { accepts, fields, slot, send, processor, parameter, validLook } from './panel-fields.mjs';
// Local Studio owner only. A reference identifies a proposed control, never
// permission to write. Only snapshot()'s resolved slot or null leaves Studio.
const profiles = 3, capacity = 8, maxSize = 8192;
const validFlow = flow => flow === 'list' || flow === 'grid' || flow === 'row';
const validRole = role => typeof role === 'string' && /^(?:mic|game|music|return|input|phone|tablet|monitor|chat)$/.test(role);
const device = (input,target) => (input ? /^(?:m:player|[il]:[a-f0-9]{64})$/ : /^o:[a-f0-9]{64}$/).test(target);
const shape = (value,count) => value && typeof value === 'object' && !Array.isArray(value) && Object.keys(value).length === count;
const unique = cards => {
  const bound = cards.filter(card=>card.id!==null);
  return new Set(bound.map(card=>card.id + ':' + card.field)).size === bound.length;
};

function storedSource(card) {
  if (!slot(card.id) || !validRole(card.role)) return false;
  const input = card.id.startsWith('in');
  const {source} = card;
  // A process card survives as a placeholder, never a reusable process ID.
  if (source === null) return input;
  if (typeof source !== 'string') return false;
  if (device(input,source)) return true;
  return /^(?:silent|interview):(?:|Potato|Banana|Standard):[1-8]x[1-8]:(?:probe|null)[0-7]$/.test(source) &&
    source.includes(':probe') === input;
}

function storedCard(card) {
  if (card && Object.hasOwn(card,'look')) {
    const {look,...binding}=card;
    return validLook(look) && storedBinding(binding);
  }
  return storedBinding(card);
}
function storedBinding(card) {
  if (card?.id===null) {
    const fx=card.fx;
    return shape(card,4) && card.readOnly===true && shape(fx,3) &&
      typeof card.field==='string' && typeof fx.kind==='string' && !!parameter(card.field,fx.kind) &&
      accepts('effects',fx.scope) && typeof fx.node==='string' && /^n[1-9]\d{0,5}$/.test(fx.node);
  }
  if (!card || !accepts(card.field,card.id) || typeof card.readOnly !== 'boolean' ||
      (!fields[card.field].write && !card.readOnly)) return false;
  if (card.id==='studio') return shape(card,3);
  if (!shape(card,5)) return false;
  if (!send(card.id)) return storedSource(card);
  const [input,code] = card.id.split(':');
  return shape(card.from,3) && shape(card.to,3) && card.from.id===input && card.to.id==='bus.'+code &&
    storedSource(card.from) && storedSource(card.to);
}

function decode(raw) {
  if (typeof raw !== 'string' || raw.length > maxSize) return;
  let value;
  try { value = JSON.parse(raw); } catch { return; }
  if (!shape(value,2) || value.v !== 1 || !Array.isArray(value.layouts) || value.layouts.length !== profiles) return;
  if (value.layouts.every(layout=>shape(layout,2) && validFlow(layout.flow) &&
      Array.isArray(layout.cards) && layout.cards.length <= capacity &&
      layout.cards.every(storedCard) && unique(layout.cards))) return value.layouts;
}

function candidates(mix,run,model) {
  const rows = new Map();
  if (!Number.isSafeInteger(run) || run <= 0 || typeof mix?.probe !== 'boolean' ||
      !Array.isArray(mix.inputs) || !Array.isArray(mix.buses) ||
      mix.inputs.length > 8 || mix.buses.length > 8) return rows;
  const items = [...mix.inputs,...mix.buses];
  const duplicate = new Set(), seen = new Map();
  for (const [i,item] of items.entries()) {
    if (!item || typeof item.target !== 'string' || !item.target) continue;
    const {id,role,target} = item;
    // Output and loopback keys may refer to the same device. Reject both,
    // and reject ambiguous user aliases without using them as identities.
    const keys = ['id:' + id, 'target:' + target.replace(/^l:/,'o:')];
    if (item.alias) keys.push('alias:' + item.alias.trim().toLowerCase());
    for (const k of keys) {
      if (seen.has(k)) {
        duplicate.add(seen.get(k));
        duplicate.add(id);
      } else seen.set(k,id);
    }
    const input = i < mix.inputs.length;
    if (!slot(id) || !validRole(role) || input !== id.startsWith('in') ||
        item.kind !== (input ? 'input' : 'physicalOutput') || !item.local || item.pending) continue;
    if (mix.probe) {
      if (target !== (input ? 'probe' + i : 'null' + (i-mix.inputs.length))) continue;
      const mode = mix.rehearsal ? 'interview' : 'silent';
      const source = mode + ':' + mix.layout + ':' + mix.inputs.length + 'x' + mix.buses.length + ':' + target;
      rows.set(id,{id,role,source});
    } else if (device(input,target)) {
      // A symbol never enters the saved JSON. A -> B -> A must not revive
      // an earlier card in this run, even on a hidden pad or another layout.
      rows.set(id,{id,role,source:target,change:model.portChanges?.get(id)});
    } else if (input && /^a:\d{1,10}:\d{1,20}$/.test(target)) rows.set(id,{id,role,source:{run,target}});
  }
  for (const id of duplicate) rows.delete(id);
  rows.set('studio',{id:'studio'});
  return rows;
}

// Resolve both sides only for requested sends. Reusing a route number after
// changing either endpoint must never silently restore a previous binding.
function resolve(rows,mix,id) {
  if (!send(id)) return rows.get(id);
  const [input,code] = id.split(':');
  const from = rows.get(input), to = rows.get('bus.'+code);
  if (from && to && mix.edges.some(e=>e.id===id && e.sourceNode===from.id && e.destinationNode===to.id))
    return {id,from,to};
}

function matches(card,row) {
  if (card.fx) return row && card.run===row.run && card.fx.kind===row.fx.kind &&
    card.fx.scope===row.fx.scope && card.fx.node===row.fx.node && matches(card.binding,row.binding);
  if (card.id==='studio') return !!row;
  if (send(card.id)) return row && matches(card.from,row.from) && matches(card.to,row.to);
  if (!row || row.role !== card.role || !card.source || (row.change && card.change!==row.change)) return false;
  if (typeof card.source === 'string') return card.source === row.source;
  return row.source.run === card.source.run && row.source.target === card.source.target;
}

// Collect only when editing or showing a processor. No meter callback walks
// a graph. The operator sees the cable address but it cannot bind a card.
function collectProcessors(rows,mix,run,model) {
  const blocked = item=>item.id===model.switching || model.unavailable?.has(item.id);
  const ambiguous=new Set();
  for (const [scope,graph] of Object.entries(mix.racks ?? {})) {
    const binding=resolve(rows,mix,scope);
    if (!binding || !accepts('effects',scope)) continue;
    // A bus belongs to its output. A send depends on both endpoints. Keep
    // the original card intact until the host reports success or failure.
    const paused=binding.from ? blocked(binding.from) || blocked(binding.to) : blocked(binding);
    for (const node of graph.nodes) {
      const id=processorId(node);
      if (!id) continue;
      if (rows.has(id)) ambiguous.add(id);
      rows.set(id,{id,fx:{scope,node:node.id,kind:node.kind},binding,run,paused});
    }
  }
  for (const id of ambiguous) rows.delete(id);
}

// Keep the card's place and a validated description across a restart. Only
// the current Studio process holds the live reference and its endpoints.
function placeholder({fx,field,look}) {
  return {id:null,fx,field,readOnly:true,look};
}

export function panelLayouts(storage,second=false,model={}) {
  const key=second ? 'fw.studio.panel.2.v1' : 'fw.studio.panel.v1';
  let layouts, persistent = false;
  function load() {
    if (layouts) return;
    try {
      if (storage === undefined) storage = globalThis.localStorage;
      const raw = storage.getItem(key);
      persistent = typeof storage.setItem === 'function';
      layouts = decode(raw);
    } catch { storage = null; }
    layouts ??= Array.from({length:profiles},()=>({flow:'list',cards:[]}));
  }
  function snapshot(mix,run,active,editing=false) {
    load();
    const rows = candidates(mix,run,model);
    const selected=active===undefined ? layouts : [layouts[active]];
    if (editing || selected.some(layout=>layout.cards.some(card=>card.fx && card.id))) collectProcessors(rows,mix,run,model);
    function project(card) {
      const row=resolve(rows,mix,card.id);
      const current=matches(card,row);
      return {
        id:current && !row.paused ? card.id : null, field:card.field, readOnly:card.readOnly,
        ...(current && row.paused ? {paused:true} : {}),
        ...(card.look ? {look:card.look.slice()} : {}),
        ...(card.fx ? {fx:card.fx} : {})
      };
    }
    const result={layouts:layouts.map(({flow,cards},index)=>active!==undefined && index!==active ? null :
      {flow,cards:cards.map(project)}),persistent};
    if (editing) result.processors=[...rows.values()].filter(row=>row.fx && !row.paused).map(({id,fx})=>({id,...fx}));
    return result;
  }
  // [slot, field, readOnly] explicitly binds a currently assigned control.
  // [previousIndex, field, readOnly] moves that exact card, even if stale.
  function save(mix,run,index,entries,flow) {
    if (!Number.isInteger(index) || index < 0 || index >= profiles || !validFlow(flow) ||
        !Array.isArray(entries) || entries.length > capacity) return false;
    load();
    const rows = candidates(mix,run,model), cards = [], retained=new Set();
    if (entries.some(entry=>processor(entry?.[0]))) collectProcessors(rows,mix,run,model);
    for (const entry of entries) {
      if (!Array.isArray(entry) || (entry.length!==3 && !(entry.length===4 && validLook(entry[3])))) return false;
      const [ref,field,readOnly,style] = entry;
      const look=style?.slice();
      if (typeof readOnly !== 'boolean') return false;
      const previous = Number.isInteger(ref);
      const binding = previous ? layouts[index].cards[ref] : resolve(rows,mix,ref);
      if (previous) {
        if (retained.has(ref)) return false;
        retained.add(ref);
        if (binding?.fx && binding.field===field) {
          cards.push({...binding,look});
          continue;
        }
      }
      if (!binding || !accepts(field,binding.id) || (previous && binding.field !== field)) return false;
      if (binding.fx && (binding.paused || !parameter(field,binding.fx.kind))) return false;
      cards.push({...binding,field,readOnly:readOnly || !fields[field].write,look});
    }
    if (!unique(cards)) return false;
    layouts[index] = {flow,cards};
    try {
      const raw = JSON.stringify({v:1,layouts},(name,value)=>
        value?.fx ? placeholder(value) : name === 'source' && typeof value !== 'string' ? null : value);
      storage.setItem(key,raw);
      persistent = true;
    } catch { persistent = false; }
    return true;
  }
  return {snapshot,save};
}
