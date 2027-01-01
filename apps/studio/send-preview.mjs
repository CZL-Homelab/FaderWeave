// SPDX-License-Identifier: AGPL-3.0-only
import { visitRoutes } from '../../packages/routes/mix.mjs';
import { plan, studioMix } from '../../packages/routes/studio.mjs';
import { listenerPolicy } from './interview.mjs';
import { listenerIsolation, validListenerMatrix } from './listener-routes.mjs';

// Check the layout too. Swapping whole columns can leave every edge consistent
// with its new neighbours while changing the meaning of an output slot.
function matchesLayout({inputs,buses,probe,layout}) {
  const expected=studioMix(inputs.length,buses.length,probe,layout);
  const matches=(row,slot)=>row.kind===slot.kind && row.id===slot.id &&
    (!probe || !row.target || row.target===slot.target);
  return expected.inputs.every((slot,i)=>matches(inputs[i],slot)) &&
    expected.buses.every((slot,j)=>matches(buses[j],slot) && buses[j].code===slot.code);
}

// plan validates every rack, even on disconnected sends. Reject a stale
// derived gate instead of previewing a dry path through a silent insert.
function gatesMatch({buses,edges},racks=[]) {
  const closed=new Set();
  for (const [i,j,ops] of racks) {
    if (ops[0][0]==='silence') closed.add(i<0?buses[j]:edges[i*buses.length+j]);
  }
  return [...buses,...edges].every(item=>Boolean(item.rackClosed)===closed.has(item));
}

function states(mix,input,sends) {
  const rows=[];
  let k=0;
  visitRoutes(mix,(edge,source,bus,reason)=>{
    if (source===input) rows.push({enabled:edge.enabled,reason,levels:sends[k]});
    k++;
  });
  return rows;
}

export function sendPreview(mix,inputId,flips=new Set()) {
  try {
    if (!(flips instanceof Set) || typeof inputId!=='string' || typeof mix?.probe!=='boolean' ||
        (mix.rehearsal!==undefined && typeof mix.rehearsal!=='boolean') ||
        !validListenerMatrix(mix) || !matchesLayout(mix)) return null;
    const {inputs,buses,edges}=mix;
    const i=inputs.findIndex(input=>input.id===inputId);
    if (i<0 || flips.size>buses.length) return null;
    const policies=mix.rehearsal ? buses.map((_,j)=>listenerPolicy(mix,j+1)) : null;
    if (policies?.includes(null)) return null;

    // Copy only changed cells. No labels, macros or other session data are
    // needed for the second matrix pass. Enabling a send cannot rewire FX.
    let draft;
    for (const id of Set.prototype.values.call(flips)) {
      const j=buses.findIndex(bus=>bus.id===id);
      if (j<0) return null;
      draft??={inputs,buses,edges:[...edges]};
      const k=i*buses.length+j;
      const {sourceNode,destinationNode,enabled,gain,rackClosed}=edges[k];
      draft.edges[k]={id:edges[k].id,sourceNode,destinationNode,enabled:!enabled,gain,rackClosed};
    }
    const graphs=mix.racks;
    if (graphs!==undefined && (!graphs || ![null,Object.prototype].includes(Object.getPrototypeOf(graphs)))) return null;
    const {sends,racks}=plan({inputs,buses,edges,racks:graphs});
    if (!gatesMatch(mix,racks)) return null;
    const before=states(mix,inputs[i],sends);
    const after=draft ? states(draft,inputs[i],plan(draft).sends) : before;
    const rows=buses.map((bus,j)=>({
      id:bus.id,before:before[j],after:after[j],
      isolation:listenerIsolation(inputs[i],i,policies?.[j]??null)
    }));
    return {trial:Boolean(policies),rows};
  } catch {
    return null;
  }
}
