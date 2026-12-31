// SPDX-License-Identifier: AGPL-3.0-only
import { assignRacks, canvasId, mixSnapshot } from '../../packages/routes/workflow.mjs';

export function sameRack(a,b) {
  // Pasting an identical-looking rack can still replace its processors.
  return a===b || Boolean(a && b && JSON.stringify(a)===JSON.stringify(b) &&
    a.nodes.every((node,i)=>canvasId(node)===canvasId(b.nodes[i])));
}

// A tag lives only as long as the console's existing bounded undo entry.
// Context changes, device rebinds and history eviction need no separate reset.
export function canvasHistory() {
  const tags=new WeakMap();
  // Layout snapshots share the stack order and eviction policy with graph
  // edits, but travel never installs their carrier mix or reaches the host.
  const layouts=new WeakMap(),attached=new WeakMap();
  function attach(entry,layout,before,after) {
    if (tags.has(entry)) attached.set(entry,{layout,before,after});
  }
  function markLayout(entry,layout,before,after) {
    layouts.set(entry,{layout,before,after});
  }
  function travelLayout(from,to,canvas,refresh) {
    const i=canvas?from.findLastIndex(e=>tags.has(e) || layouts.has(e)):from.length-1;
    const entry=from[i], edit=layouts.get(entry);
    if (!edit) return false;
    const {layout,before,after}=edit;
    from.splice(i,1);
    to.push(entry);
    layouts.set(entry,{layout,before:after,after:before});
    layout.restore(before);
    refresh?.(layout,before);
    return true;
  }
  function mark(before,after) {
    const ids=new Set([...Object.keys(before.racks ?? {}),...Object.keys(after.racks ?? {})]);
    const scopes=[...ids].filter(id=>!sameRack(before.racks?.[id],after.racks?.[id]));
    const sends=after.edges.filter((edge,i)=>edge.enabled!==before.edges[i]?.enabled).map(e=>e.id);
    if (!scopes.length && !sends.length) return false;
    tags.set(before,{scopes,sends});
    return true;
  }
  function transfer(entry,inverse) {
    if (tags.has(entry)) tags.set(inverse,tags.get(entry));
    const change=attached.get(entry);
    if (change) {
      const {layout,before,after}=change;
      layout.restore(before);
      attached.set(inverse,{layout,before:after,after:before});
      attached.delete(entry);
    }
    tags.delete(entry);
  }

  // Move the newest graph edit past independent controls. Update their undo
  // snapshots too, so a later mixer undo cannot restore the discarded graph.
  // Build all candidates first: a recorder lock, processor limit or conflicting
  // edit to the same rack must leave both histories and the live mix intact.
  function travel(model,from,to,allowed) {
    const i=from.findLastIndex(entry=>tags.has(entry));
    if (i<0) return 'none';
    const entry=from[i], {scopes,sends}=tags.get(entry);
    const project=mix=>{
      const racks={...mix.racks};
      for (const id of scopes) {
        if (entry.racks?.[id]) racks[id]=entry.racks[id];
        else delete racks[id];
      }
      const next=mixSnapshot(mix);
      for (const id of sends) {
        const edge=next.edges.find(e=>e.id===id), previous=entry.edges.find(e=>e.id===id);
        if (!edge || !previous || edge.enabled===previous.enabled) throw Error('Send changed');
        edge.enabled=previous.enabled;
      }
      assignRacks(next,racks);
      return next;
    };
    const skipped=from.slice(i+1);
    if (skipped.some(mix=>scopes.some(id=>!sameRack(mix.racks?.[id],model.mix.racks?.[id])))) return 'blocked';
    let next, rebased;
    try {
      next=project(model.mix);
      if (!allowed(next)) return 'blocked';
      rebased=skipped.map(project);
    } catch { return 'blocked'; }
    transfer(entry,model.mix);
    from.splice(i,from.length-i,...rebased);
    to.push(model.mix);
    model.mix=next;
    return 'moved';
  }
  return {mark,transfer,travel,markLayout,travelLayout,attach};
}
