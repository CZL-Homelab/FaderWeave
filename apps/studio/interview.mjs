// SPDX-License-Identifier: AGPL-3.0-only
import { studioMix } from '../../packages/routes/studio.mjs';

// Five independent tone generators. These labels never identify real devices.
const sources = ['hostMic','phoneMic','tabletMic','obsReturn','playerTrack'];
const outputs = ['monitor','obsSend','phoneReturn','tabletReturn'];
const exclude = [[],[4],[2,4],[3,4]];
const risks = ['in2:A3','in3:A4','in4:A2','in4:A3','in4:A4'];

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

export function returnsToSelf(mix) {
  return mix?.rehearsal ? mix.edges.filter(edge=>edge.enabled && risks.includes(edge.id)) : [];
}
