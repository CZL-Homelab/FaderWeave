// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { channels, trace } from '../packages/routes/mix.mjs';
import { limits, plan, studioMix } from '../packages/routes/studio.mjs';
import { addChannel, connectBatch, createRouter, edgeKey, levels, reorderChannels,
  setEdge, setMuted, start, stop } from './research/sparse-router.mjs';

test('an 8 by 8 synthetic Studio plan agrees on every shared gate, in either display order', () => {
  assert.deepEqual(limits,{inputs:8,outputs:8,scenes:24});
  const mix=studioMix(8,8,true);
  // Probe faders start below unity. Only the send gain belongs to this model.
  let router=createRouter(16);
  const ids=new Map();
  for (const item of channels(mix)) {
    item.gain=0;
    router=addChannel(router,item.kind==='input'?'input':'output');
    ids.set(item.id,router.channels.at(-1).id);
  }
  const sends=mix.edges.map(({sourceNode,destinationNode})=>({
    from:ids.get(sourceNode), to:ids.get(destinationNode)
  }));
  const keys=sends.map(({from,to})=>edgeKey(from,to));
  router=start(connectBatch(router,sends));
  const check=()=>{
    const actual=new Map(levels(router).map(row=>[row.key,row]));
    const expected=plan(mix).sends;
    assert.equal(actual.size,64);
    assert.equal(expected.length,64);
    trace(mix).forEach(({reason},i)=>{
      const row=actual.get(keys[i]);
      assert.equal(row.reason,reason,keys[i]);
      assert.deepEqual([row.level,row.level],expected[i],keys[i]);
    });
  };
  for (const edge of mix.edges) edge.enabled=true;
  check();
  router=reorderChannels(router,[...router.display].reverse());
  // Send keys use identity. Lexical ordering of c10 and c9 is not matrix order.
  for (const [i,patch] of [[28,{gain:-6}],[29,{enabled:false}],[43,{gain:-60}],[5,{gain:12}]]) {
    Object.assign(mix.edges[i],patch);
    router=setEdge(router,keys[i],patch);
    check();
  }
  for (const item of [mix.inputs[3],mix.buses[5],mix.inputs[3],mix.buses[5]]) {
    item.mute=!item.mute;
    router=setMuted(router,ids.get(item.id),item.mute);
    check();
  }
  // plan() has no run flag. Stop is an independent outer gate.
  router=stop(router);
  assert.ok(levels(router).every(row=>row.reason==='stopped' && row.level===0));
  router=start(router);
  check();
});
