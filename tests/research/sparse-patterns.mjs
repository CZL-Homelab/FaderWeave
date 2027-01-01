// SPDX-License-Identifier: AGPL-3.0-only

// Shared synthetic workloads for the capacity test and the optional benchmark.
export function fullFanIn(inputs, outputs, {fanIn}, pattern) {
  if (pattern!=='concentrated' && pattern!=='rotating-eight') throw Error('Unknown workload');
  const requests=[];
  for (const [j,to] of outputs.entries()) {
    const first=pattern==='rotating-eight'?j:0;
    for (let k=0;k<fanIn;k++) requests.push({from:inputs[(first+k)%inputs.length],to});
  }
  return requests;
}
