// SPDX-License-Identifier: AGPL-3.0-only
import {
  assignRacks, canvasId, editGraph, emptyGraph, processorId, withRecorder, withoutRecorder, makePreset
} from '../../packages/routes/workflow.mjs';
import { editCanvas } from './canvas-edit.mjs';
import { instantiateTemplate } from './canvas-templates.mjs';
import { sameRack } from './canvas-history.mjs';

const byScope=keys=>{
  const result=new Map();
  for (const key of new Set(keys)) {
    const [scope,id]=key.split('/');
    if (!result.has(scope)) result.set(scope,[]);
    if (id) result.get(scope).push(id);
  }
  return result;
};

// One validated transaction across the whole selection, including frames
// spanning sends and bus sums. Neither view stores a second copy of the mix.
export function canvasModel({model,apply,recorder,openCard}) {
  let owner, clipboard;
  const restores=new Map();
  // The optional upstream paste must never bind to a recycled cable address,
  // another device, another scene or a changed source graph.
  function upstream(scope) {
    const part=clipboard?.[0];
    if (!part || part.scope!==scope || part.owner!==model.positions ||
        !sameRack(part.source,model.mix.racks?.[scope])) return [];
    const chosen=new Set(part.ids);
    return part.source.links.filter(l=>chosen.has(l.to) && !chosen.has(l.from));
  }
  function change(command,keys,args={}) {
    if (owner!==model.positions) {
      owner=model.positions;
      restores.clear();
    }
    const {mix}=model, racks={...mix.racks}, batches=byScope(keys);
    const added=[];
    if (!batches.size) return false;
    const template=command==='template';
    if (template && (!Array.isArray(args.parts) || args.parts.length!==keys.length ||
        batches.size!==keys.length || keys.some(key=>key.includes('/') ||
          ![...mix.edges,...mix.buses].some(item=>item.id===key)))) return false;
    const nodes=keys.map(key=>{
      const [scope,id]=key.split('/');
      return racks[scope]?.nodes.find(n=>n.id===id);
    });
    if (command==='panel') return !!openCard(processorId(nodes[0]));
    if (command==='copy') {
      if (batches.size!==1) return false;
      clipboard=[...batches].map(([scope,ids])=>({scope,ids,owner:model.positions,source:editGraph(racks[scope])}));
      return true;
    }
    if (command==='paste' || command==='paste-inputs') {
      if (!clipboard) return false;
      if (batches.size!==1) return false;
    }
    const toggle=command.startsWith('toggle-');
    const field=command==='toggle-mute'?'muted':'bypass';
    const eligible=nodes.filter(canvasId);
    const mark=field+'-'+eligible.map(canvasId).sort().join(',');
    const on=toggle && !eligible.every(n=>n[field]);
    const previous=restores.get(mark);
    const retained=on ? new Set(eligible.filter(n=>n[field]).map(canvasId)):null;
    try {
      for (const [scope,ids] of batches) {
        const graph=racks[scope] ?? emptyGraph();
        const first=graph.nodes.find(n=>n.id===ids[0]);
        let next;
        if (toggle || ['enable','bypass','mute','unmute'].includes(command)) {
          const targets=graph.nodes.filter(n=>ids.includes(n.id) && n.kind!=='note' &&
            !(toggle && !on && previous?.has(canvasId(n)))).map(n=>n.id);
          if (!targets.length) continue;
          const op=toggle ? (field==='muted'?(on?'mute':'unmute'):(on?'bypass':'enable')):command;
          next=editCanvas(graph,op,targets);
        } else if (command==='change' || command==='color') {
          next=editGraph(graph);
          const dst=next.nodes.find(n=>n.id===first.id);
          if (command==='color') dst.color=args.value;
          else if (dst.kind==='note') dst.text=args.index;
          else if (Array.isArray(args.index)) dst.values=[...args.index];
          else dst.values[args.index]=args.value;
        } else if (command==='record-tap') next=withRecorder(graph);
        else if (command==='remove-tap') next=withoutRecorder(graph);
        else if (command==='preset') {
          next=makePreset(args.id);
          if (graph.nodes.some(n=>n.id==='rec')) next=withRecorder(next);
        } else if (template) {
          next=instantiateTemplate(graph,args.parts[keys.indexOf(scope)]);
        } else if (command==='duplicate') {
          next=editCanvas(graph,'paste',[],{source:graph,ids});
        } else if (command==='paste' || command==='paste-inputs') {
          const part=clipboard[0];
          next=editCanvas(graph,'paste',[],{source:part.source,ids:part.ids});
          if (command==='paste-inputs') {
            const incoming=upstream(scope);
            if (!incoming.length) return false;
            const copies=next.nodes.slice(graph.nodes.length);
            for (const {from,to,port} of incoming) {
              next=editCanvas(next,'link',[],{from,to:copies[part.ids.indexOf(to)].id,port});
            }
          }
        } else next=editCanvas(graph,command,ids,args);
        if (!recorder.allowed(scope,next)) return false;
        for (const n of next.nodes) {
          if (n.id!=='rec' && !graph.nodes.some(p=>p.id===n.id)) added.push(scope+'/'+n.id);
        }
        const direct=next.nodes.length===2 && next.links.length===1 && !next.bypass;
        if (direct) delete racks[scope];
        else racks[scope]=next;
      }
      if ([...batches.keys()].every(key=>sameRack(mix.racks?.[key],racks[key]))) return [];
      apply(()=>assignRacks(mix,racks),false,true);
    } catch { return false; }
    if (toggle) {
      if (on) restores.set(mark,retained);
      // Keep the last mask for a subsequent undo of the restore.
      if (restores.size>64) restores.delete(restores.keys().next().value);
    }
    return added;
  }
  return {change,upstream,canPaste:()=>!!clipboard,recorder};
}
