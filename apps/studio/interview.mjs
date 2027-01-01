// SPDX-License-Identifier: AGPL-3.0-only
import { studioMix } from '../../packages/routes/studio.mjs';
import { trace } from '../../packages/routes/mix.mjs';

// Five independent tone generators. These labels never identify real devices.
const sources = ['hostMic','phoneMic','tabletMic','obsReturn','playerTrack'];
const outputs = ['monitor','obsSend','phoneReturn','tabletReturn'];
const exclude = [[],[4],[2,4],[3,4]];
const risks = exclude.flatMap((rows,j)=>rows.map(i=>'in'+i+':A'+(j+1)));
const fields = new Set(['inputs','buses','edges','layout','probe','rehearsal','racks','macros']);
const edgeFields = new Set(['id','sourceNode','destinationNode','enabled','gain','rackClosed']);

// Only the fixed probe has trusted slot identities. Fail closed on a future
// inter-bus graph rather than assuming that a direct-send mask still suffices.
export function listenerPolicy(mix,listener) {
  if (!Number.isInteger(listener) || listener<1 || listener>4 ||
      mix?.probe!==true || mix.rehearsal!==true || Object.keys(mix).some(k=>!fields.has(k)) ||
      !Array.isArray(mix.inputs) || mix.inputs.length!==5 ||
      !Array.isArray(mix.buses) || mix.buses.length!==4 ||
      !Array.isArray(mix.edges) || mix.edges.length!==20) return null;
  for (const [i,input] of mix.inputs.entries()) {
    if (input?.id!=='in'+(i+1) || input.target!=='probe'+i || !input.local) return null;
  }
  for (const [j,bus] of mix.buses.entries()) {
    const code = 'A'+(j+1);
    if (bus?.code!==code || bus.id!=='bus.'+code || bus.target!=='null'+j || !bus.local) return null;
    for (const [i,input] of mix.inputs.entries()) {
      const edge = mix.edges[i*4+j];
      if (edge?.sourceNode!==input.id || edge.destinationNode!==bus.id ||
          edge.id!==input.id+':'+code || Object.keys(edge).some(k=>!edgeFields.has(k))) return null;
    }
  }
  // A1 and A2 keep the actual sends. Both guest previews also quarantine
  // the entire OBS return, even when the guest's A2 send happens to be off.
  const excluded = listener<=2 ? 0 : exclude[listener-1].reduce((bits,i)=>bits | (1<<(i-1)),0);
  return {bus:mix.buses[listener-1],excluded};
}

// Validate the native acknowledgement against the listener and open B
// sends. The effective native plan can further narrow these with a held key.
export function listenerVoices(mix,listener,levels,requirePlayer=false) {
  const policy = listenerPolicy(mix,listener);
  if (!policy || levels?.length!==5) return 0;
  const open = trace(mix).filter(path=>path.bus===policy.bus);
  const audible = i=>open[i].open && levels[i][0]>-60 && levels[i][1]>-60;
  if (requirePlayer && !audible(4)) return 0;
  let keys = 0;
  for (let i=0;i<3;i++) if (audible(i)) keys |= 1<<i;
  return keys & ~policy.excluded;
}

export function musicDuckKeys(mix,listener,levels) {
  return listenerVoices(mix,listener,levels,true);
}

export function interviewMix() {
  const mix = studioMix(5,4,true);
  mix.rehearsal = true;
  mix.inputs.forEach((item,i)=>{
    item.titleKey = sources[i];
    item.role = ['mic','phone','tablet','return','music'][i];
    item.gain = [-4,-6,-6,-9,-14][i];
  });
  mix.buses.forEach((bus,i)=>{
    bus.titleKey = outputs[i];
    bus.role = i === 0 ? 'monitor' : 'chat';
  });
  mix.edges.forEach((edge,i)=>{
    edge.enabled = !exclude[i%4].includes(Math.floor(i/4)+1);
  });
  return mix;
}

export const returnRisk = edgeId=>risks.includes(edgeId);

export function returnsToSelf(mix) {
  return mix?.rehearsal ? mix.edges.filter(edge=>edge.enabled && returnRisk(edge.id)) : [];
}
