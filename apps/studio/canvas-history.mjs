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
  function mark(before,after) {
    const ids=new Set([...Object.keys(before.racks ?? {}),...Object.keys(after.racks ?? {})]);
    const scopes=[...ids].filter(id=>!sameRack(before.racks?.[id],after.racks?.[id]));
    if (!scopes.length) return false;
    tags.set(before,scopes);
    return true;
  }
  function transfer(entry,inverse) {
    if (tags.has(entry)) tags.set(inverse,tags.get(entry));
    tags.delete(entry);
  }

  // Move the newest graph edit past independent controls. Update their undo
  // snapshots too, so a later mixer undo cannot restore the discarded graph.
  // Build all candidates first: a recorder lock, processor limit or conflicting
  // edit to the same rack must leave both histories and the live mix intact.
  function travel(model,from,to,allowed) {
    const i=from.findLastIndex(entry=>tags.has(entry));
    if (i<0) return 'none';
    const entry=from[i], scopes=tags.get(entry);
    const project=mix=>{
      const racks={...mix.racks};
      for (const id of scopes) {
        if (entry.racks?.[id]) racks[id]=entry.racks[id];
        else delete racks[id];
      }
      const next=mixSnapshot(mix);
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
  return {mark,transfer,travel};
}
