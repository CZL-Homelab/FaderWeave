// SPDX-License-Identifier: AGPL-3.0-only
import { visitRoutes } from '../../packages/routes/mix.mjs';
import { plan } from '../../packages/routes/studio.mjs';
import { listenerIsolation, previewMatrix } from './listener-routes.mjs';

export function sendPreview(mix,inputId,flips=new Set()) {
  if (!(flips instanceof Set) || typeof inputId!=='string') return null;
  const matrix=previewMatrix(mix);
  if (!matrix) return null;
  const {inputs,buses,edges}=mix;
  const i=inputs.findIndex(input=>input.id===inputId);
  if (i<0 || flips.size>buses.length) return null;

  // Changing a send leaves the validated FX gates intact. The second pass
  // only needs the matrix, so it does not compile the graph again.
  const draft={inputs,buses,edges:edges.slice()};
  for (const id of flips) {
    const j=buses.findIndex(bus=>bus.id===id);
    if (j<0) return null;
    const k=i*buses.length+j;
    const {sourceNode,destinationNode,enabled,gain,rackClosed}=edges[k];
    draft.edges[k]={id:edges[k].id,sourceNode,destinationNode,enabled:!enabled,gain,rackClosed};
  }
  let proposed=matrix;
  if (flips.size) {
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
