// SPDX-License-Identifier: AGPL-3.0-only
// Snapshot the requested maps only at gesture boundaries. Store deltas on
// the bounded Studio undo stack, never DOM elements or an audio session.
export function beginVisual(layout, maps, ids=[]) {
  const states=maps.map(map=>[map,structuredClone(map)]);
  return (record,attach=false)=>{
    const before={changes:[],ids},after={changes:[],ids};
    for (const [map,previous] of states) {
      for (const id of new Set([...map.keys(),...previous.keys()])) {
        const from=previous.get(id),to=map.get(id);
        if (JSON.stringify(from)===JSON.stringify(to)) continue;
        before.changes.push([map,id,from]);
        after.changes.push([map,id,structuredClone(to)]);
      }
    }
    if (before.changes.length) record?.(layout,before,after,attach);
  };
}

export function restoreVisual(snapshot) {
  for (const [map,id,value] of snapshot.changes) {
    if (value===undefined) map.delete(id);
    else map.set(id,structuredClone(value));
  }
}
