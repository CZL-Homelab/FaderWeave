// SPDX-License-Identifier: AGPL-3.0-only
// A scheduling experiment, with frame counters only. No sink, transport,
// audio callback, file selection or binding to Studio's recording command.
import { listenerPaths } from './listener-paths.mjs';

// One programme clock. Both stems are downstream of the programme gates.
// Model the same unread-frame ceiling and PCM24 frame limit as Recorder.
const capacity=65536, maxFrames=Math.floor((2**32-1-44)/6);
const programme=[
  {id:'n1',kind:'sum',inputs:['in1','in2']},
  {id:'n2',kind:'sum',inputs:['in3','in4']},
  {id:'n3',kind:'sum',inputs:['n1','n2']},
  {id:'n4',kind:'sum',inputs:['n3','in5']}
];

export function stemClock() {
  let ticket, accepted=0, reason=null, phase='idle';
  const written=[0,0,0];
  function close(error) {
    if (phase!=='running' && phase!=='draining') return;
    reason ??= error;
    phase=reason ? 'failed' : 'draining';
    if (!reason && written.every(n=>n===accepted)) phase='complete';
  }
  function fail(error) {
    close(error);
    return null;
  }
  return {
    status:()=>({phase,reason,accepted,written:[...written]}),
    // Test precondition only. There is no authorisation protocol here.
    begin({local,confirmed}) {
      if (local!==true || confirmed!==true || phase==='running' || phase==='draining') return null;
      ticket=Symbol();
      reason=null;
      phase='running';
      accepted=0;
      written.fill(0);
      return ticket;
    },
    offer(token,mix,first,count) {
      if (phase!=='running' || token!==ticket) return null;
      if (first!==accepted || !Number.isSafeInteger(count) || count<=0) return fail('clock');
      if (count>maxFrames-accepted) return fail('limit');
      if (count>capacity-(accepted-Math.min(...written))) return fail('overflow');
      let mask;
      try { mask=listenerPaths(mix,2,programme,'n4').audio; }
      catch { return fail('interrupted'); }
      // Reserve the same interval for all three. A muted source contributes
      // silence for that interval and never shortens a stem.
      accepted+=count;
      return {first,count,programme:mask,host:mask & 1,guest:mask & 2};
    },
    acknowledge(token,track,through) {
      if (token!==ticket || (phase!=='running' && phase!=='draining')) return;
      if (!Number.isInteger(track) || track<0 || track>=written.length ||
          !Number.isSafeInteger(through) || through<written[track] || through>accepted) {
        return fail('write');
      }
      written[track]=through;
      if (phase==='draining') close(null);
    },
    stop(token) {
      if (token===ticket) close(accepted ? null : 'empty');
    },
    writeFailure(token) {
      if (token===ticket) close('write');
    }
  };
}
