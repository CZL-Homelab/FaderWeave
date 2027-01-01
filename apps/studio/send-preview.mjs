// SPDX-License-Identifier: AGPL-3.0-only
import { visitRoutes } from '../../packages/routes/mix.mjs';
import { plan } from '../../packages/routes/studio.mjs';
import { listenerIsolation, previewMatrix } from './listener-routes.mjs';

// Compare projected matrix states, independent of the send checkbox. Only two
// open paths have a meaningful level ratio. A hard-panned side can stay silent.
export function sendImpact({before,after}) {
  const wasOpen=before.reason==='open', open=after.reason==='open';
  if (!wasOpen || !open) return {change:open?'opened':wasOpen?'closed':'blocked',delta:null};
  const delta=before.levels.map((v,i)=>v>0 && after.levels[i]>0?20*Math.log10(after.levels[i]/v):null);
  const changed=before.levels.some((v,i)=>v!==after.levels[i]);
  return {change:changed?'level':'same',delta};
}

const gainOk=value=>Number.isFinite(value) && value>=-60 && value<=12;

export function sendPreview(mix,inputId,flips=new Set(),gains=new Map()) {
  if (!(flips instanceof Set) || !(gains instanceof Map) || typeof inputId!=='string') return null;
  const matrix=previewMatrix(mix);
  if (!matrix) return null;
  const {inputs,buses,edges}=mix;
  const i=inputs.findIndex(input=>input.id===inputId);
  if (i<0 || flips.size>buses.length || gains.size>buses.length) return null;

  // Flip and gain are independent edits. Copy a changed send once, even
  // when it has both edits. The second plan can reuse the validated FX gates.
  const draft={inputs,buses,edges:edges.slice()};
  const changed=new Set([...flips,...gains.keys()]);
  for (const id of changed) {
    const j=buses.findIndex(bus=>bus.id===id);
    if (j<0) return null;
    const k=i*buses.length+j;
    const {sourceNode,destinationNode,enabled,gain,rackClosed}=edges[k];
    const next=gains.has(id)?gains.get(id):gain;
    if (!gainOk(next)) return null;
    draft.edges[k]={id:edges[k].id,sourceNode,destinationNode,
      enabled:flips.has(id)?!enabled:enabled,gain:next,rackClosed};
  }
  let proposed=matrix;
  if (changed.size) {
    const reasons=[];
    visitRoutes(draft,(_edge,_input,_bus,reason)=>reasons.push(reason));
    proposed={sends:plan(draft).sends,reasons};
  }
  const rows=buses.map((bus,j)=>{
    const k=i*buses.length+j;
    return {
      id:bus.id,
      before:{enabled:edges[k].enabled,reason:matrix.reasons[k],levels:matrix.sends[k]},
      after:{enabled:draft.edges[k].enabled,reason:proposed.reasons[k],levels:proposed.sends[k]},
      isolation:listenerIsolation(inputs[i],i,matrix.policies?.[j])
    };
  });
  return {trial:Boolean(matrix.policies),rows};
}
