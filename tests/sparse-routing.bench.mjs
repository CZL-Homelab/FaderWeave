// SPDX-License-Identifier: AGPL-3.0-only
// Run manually with node --expose-gc tests/sparse-routing.bench.mjs.
import { fullFanIn } from './research/sparse-patterns.mjs';
import { performance } from 'node:perf_hooks';
import { deepStrictEqual, equal } from 'node:assert/strict';
import { addChannel, connect, connectBatch, createRouter, snapshot, start, summarize, tiers }
  from './research/sparse-router.mjs';

function run(tier, batch, pattern) {
  global.gc?.();
  const heap=process.memoryUsage().heapUsed;
  const before=performance.now();
  let router=createRouter(tier);
  for (const kind of ['input','output']) {
    for (let i=0;i<tier;i++) router=addChannel(router,kind,kind+i);
  }
  const ids=router.channels.map(channel=>channel.id);
  const edges=fullFanIn(ids.slice(0,tier),ids.slice(tier),tiers[tier],pattern);
  if (batch) router=connectBatch(router,edges);
  else for (const {from,to} of edges) router=connect(router,from,to);
  const build=performance.now()-before;
  router=start(router);
  const t=performance.now();
  const report=summarize(router);
  const sweep=performance.now()-t;
  const delta=process.memoryUsage().heapUsed-heap;
  equal(report.open,tiers[tier].edges);
  deepStrictEqual(report.scans,{channelScans:tier*2,edgeScans:edges.length});
  const file=snapshot(router);
  return {build,sweep,delta,bytes:Buffer.byteLength(JSON.stringify(file)),edges:file.edges};
}

for (const pattern of ['concentrated','rotating-eight']) for (const tier of [16,32,64,128]) {
  const single=[], batch=[];
  for (let i=0;i<5;i++) {
    // Alternate order to share warmup and host noise.
    if (i%2) batch.push(run(tier,true,pattern));
    single.push(run(tier,false,pattern));
    if (!(i%2)) batch.push(run(tier,true,pattern));
    deepStrictEqual(batch[i].edges,single[i].edges);
  }
  const ms=(runs,key)=>runs.map(r=>Number(r[key].toFixed(3))).sort((a,b)=>a-b);
  console.log(JSON.stringify({pattern,tier,edges:tiers[tier].edges,bytes:batch[0].bytes,
    singleMs:ms(single,'build'),batchMs:ms(batch,'build'),sweepMs:ms(batch,'sweep'),
    maxBatchHeapDelta:Math.max(...batch.map(r=>r.delta))}));
}
