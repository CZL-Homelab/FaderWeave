// SPDX-License-Identifier: AGPL-3.0-only
// Run manually with node --expose-gc tests/sparse-routing.bench.mjs.
import { performance } from 'node:perf_hooks';
import { deepStrictEqual, equal } from 'node:assert/strict';
import { addChannel, connect, connectBatch, createRouter, snapshot, start, summarize, tiers }
  from './research/sparse-router.mjs';

function run(tier, batch) {
  global.gc?.();
  const heap=process.memoryUsage().heapUsed;
  const before=performance.now();
  let router=createRouter(tier);
  for (const kind of ['input','output']) {
    for (let i=0;i<tier;i++) router=addChannel(router,kind,kind+i);
  }
  const edges=[];
  for (let j=0;j<tier;j++) {
    for (let i=0;i<tiers[tier].fanIn;i++) edges.push({from:'c'+(i+1),to:'c'+(tier+j+1)});
  }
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

for (const tier of [16,32,64,128]) {
  const single=[], batch=[];
  for (let i=0;i<5;i++) {
    // Alternate order to share warmup and host noise.
    if (i%2) batch.push(run(tier,true));
    single.push(run(tier,false));
    if (!(i%2)) batch.push(run(tier,true));
    deepStrictEqual(batch[i].edges,single[i].edges);
  }
  const ms=(runs,key)=>runs.map(r=>Number(r[key].toFixed(3))).sort((a,b)=>a-b);
  console.log(JSON.stringify({tier,edges:tiers[tier].edges,bytes:batch[0].bytes,
    singleMs:ms(single,'build'),batchMs:ms(batch,'build'),sweepMs:ms(batch,'sweep'),
    maxBatchHeapDelta:Math.max(...batch.map(r=>r.delta))}));
}
