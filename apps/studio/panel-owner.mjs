// SPDX-License-Identifier: AGPL-3.0-only
import { panelLayouts } from './panel-layout.mjs';
import { controlLink } from './control.mjs';
import { platform } from './host.mjs';
import { decodeCard, fields, liveCard, send, parameter, processor } from './panel-fields.mjs';
import { catalog } from '../../packages/routes/workflow.mjs';

// The native host, never a field in a pad request, identifies the sender.
// Keep the second owner lazy. A shared revision counter makes replay between
// windows fail even when both have identical controls on the same channel.
export function desktopPanels({post,take,locate,storage,...studio}) {
  let second, revision=0;
  const nextRevision=()=>++revision;
  const loads=[undefined,undefined];
  function create(extra) {
    const prefix=extra ? 'deck2' : 'deck';
    const watch=enabled=>post(prefix+'-watch:'+(enabled?'on':'off'));
    function load(run,enabled) {
      const before=loads.includes(run);
      loads[Number(extra)]=enabled ? run : undefined;
      if (before!==loads.includes(run)) post({action:'panelLoad',run,enabled});
    }
    const panel=panelOwner(watch,storage,{model:studio.model,load,take,locate:target=>locate(target,extra),second:extra});
    return controlLink({...studio,panel,nextRevision,send:data=>post(prefix+':'+JSON.stringify(data))});
  }
  const first=create(false);
  return {
    pick:first.pick,
    receive(message,extra=false) {
      if (!extra) return first.receive(message);
      if (platform.name!=='windows') return;
      if (!second && message==='ready') second=create(true);
      return second?.receive(message);
    },
    sync() { first.sync(); second?.sync(); },
    meters(levels,load) { first.meters(levels,load); second?.meters(levels,load); },
    record() { first.record(); second?.record(); }
  };
}

function rackSummary(rack,blocked) {
  const nodes = rack?.nodes.filter(n=>n.kind!=='note' && Object.hasOwn(catalog,n.kind)) ?? [];
  // Never project node text, graph parameters, preset names or annotations.
  const muted=nodes.filter(n=>n.muted).length;
  return {total:nodes.length,bypassed:nodes.filter(n=>n.bypass && !n.muted).length,
    ...(muted ? {muted} : {}),...(blocked ? {blocked:true} : {}),bypass:!!rack?.bypass};
}

// Lives in Studio, never in the optional phone bridge. Window and layout
// operations cannot call apply(), open devices or recall a scene.
export function panelOwner(watch,storage,{model,load=()=>{},take=()=>null,locate,second=false}={}) {
  const store = panelLayouts(storage,second,model);
  let run, index = -1, locked = false, editing = false, watching = true;
  let selected, loadRun, showingTake = false;
  function demand(meters,observingLoad = false,recording = false) {
    showingTake = recording;
    const next = observingLoad ? run : undefined;
    if (loadRun !== next) {
      if (loadRun !== undefined) load(loadRun,false);
      if (next !== undefined) load(next,true);
      loadRun = next;
    }
    if (watching !== meters) {
      watching = meters;
      watch(meters);
    }
  }
  function pick(current,id) {
    if (run === current && (locked || editing)) return false;
    if (run !== current || index < 0) index = 0;
    locked = false;
    run = current;
    editing = true;
    selected = id;
    return true;
  }
  function project(view,mix,changed,state,routeStats) {
    if (run !== view.run) {
      run = view.run;
      locked = false;
      index = second ? 0 : -1;
      editing = false;
    } else if (changed) editing = false;
    if (!editing) selected = undefined;
    if (view.mode === 'idle') return [];
    const panel = view.panel = {index,locked,editing};
    if (index < 0) return view.rows;
    const {layouts,persistent,processors} = store.snapshot(mix,run,index,editing);
    Object.assign(panel,layouts[index],{persistent});
    if (editing) {
      if (processors.length) panel.processors=processors;
      if (selected && (!processor(selected) || processors.some(p=>p.id===selected))) panel.pick = selected;
      // Changing mixer values must not replace an in-progress form.
      view.rows = view.rows.map(({id,tag,label})=>({id,tag,label}));
      return [];
    }
    // A gain change or send edit must not interrupt a mute-only card.
    const visible = new Map();
    const sends = new Map();
    // assignRacks already evaluated the real output gate. Project the result
    // without running the compiler again for each card on each window.
    const blocked=id=>mix.racks?.[id]?.bypass &&
      (send(id) ? mix.edges : mix.buses).find(item=>item.id===id)?.rackClosed;
    if (panel.cards.some(card=>card.field==='paths' || send(card.id))) {
      routeStats(mix,view.rows,(edge,reason)=>{
        sends.set(edge.id,{enabled:edge.enabled,open:reason==='open',gain:edge.gain});
      });
    }
    for (const {id,field,fx} of panel.cards) {
      if (!id) continue;
      if (fx) {
        const graph=mix.racks[fx.scope];
        const node=graph.nodes.find(n=>n.id===fx.node);
        const spec=parameter(field,fx.kind);
        const value=node?.values?.[fields[field].index];
        if (!visible.has(id)) visible.set(id,{id,bypass:!!node?.bypass,rackBypass:graph.bypass,
          ...(blocked(fx.scope) ? {blocked:true} : {}),...(node?.muted ? {muted:true} : {})});
        visible.get(id)[field]=Number.isFinite(value) && value>=spec.min && value<=spec.max ? value : null;
        continue;
      }
      if (id==='studio') {
        if (!visible.has(id)) visible.set(id,{id});
        if (field==='keys') visible.get(id).keys = !(state.keysAvailable ?? platform.shortcuts) ? null : state.checkingKeys ? 'pending' : {
          active:state.globalCount ?? 0,busy:state.busy?.length ?? 0,missing:!!state.unassignedKeys
        };
        continue;
      }
      if (send(id)) {
        if (!visible.has(id)) visible.set(id,{id,tag:id.replace(':',' → ').toUpperCase()});
        if (field==='send') visible.get(id).send = sends.get(id);
      } else {
        const row = view.rows.find(item=>item.id===id);
        if (!row) continue;
        if (!visible.has(id)) visible.set(id,{id,tag:row.tag,label:row.label,input:row.input,role:row.role});
        if (field==='paths') visible.get(id).paths = [row.open,row.total];
        if (fields[field].write) visible.get(id)[field] = row[field];
      }
      if (field==='effects') visible.get(id).effects = rackSummary(mix.racks?.[id],blocked(id));
    }
    view.rows = [...visible.values()];
    return panel.cards.filter(liveCard);
  }
  function receive(request,mix) {
    const n = Object.keys(request).length;
    if (request.panel === 'lock' && n === 4 && !editing && typeof request.value === 'boolean') {
      locked = request.value;
      return true;
    }
    if (locked) return false;
    if (request.panel === 'select' && n === 4 && !editing &&
        Number.isInteger(request.index) && request.index >= -1 && request.index <= 2) {
      index = request.index;
      return true;
    }
    if (index < 0) return false;
    if (request.panel === 'edit' && n === 3 && !editing) {
      editing = true;
      return true;
    }
    if (!editing) return false;
    if (request.panel === 'cancel' && n === 3) {
      editing = false;
      return true;
    }
    if (request.panel === 'save' && n === 5 && Array.isArray(request.cards) &&
        store.save(mix,run,index,request.cards.map(decodeCard),request.flow)) {
      editing = false;
      return true;
    }
    return false;
  }
  function allows(mix,id,field) {
    if (locked || editing) return false;
    return index < 0 || store.snapshot(mix,run,index).layouts[index].cards.some(card=>
      card.id === id && card.field === field && !card.readOnly);
  }
  // Resolve the saved card again at click time. A cable address, index or
  // metadata from the other window must never decide which graph opens.
  function reveal(request,mix) {
    if (locked) return 'locked';
    if (!locate || editing || index<0 || Object.keys(request).length!==5 || !processor(request.id)) return 'stale';
    const {cards}=store.snapshot(mix,run,index).layouts[index];
    const card=cards.find(c=>c.fx && c.id===request.id && c.field===request.field);
    if (!card) return 'stale';
    const result=locate({id:card.id,...card.fx,index:fields[card.field].index});
    return result==='located' || result==='busy' ? result : 'stale';
  }
  const canPick=(mix,current,id)=>processor(id) && store.snapshot(mix,current,0,true).processors.some(p=>p.id===id);
  return {project,receive,allows,demand,pick,canPick,reveal,readTake:()=>showingTake ? take(run) : undefined,needsRoutes:current=>run !== current || index < 0};
}
