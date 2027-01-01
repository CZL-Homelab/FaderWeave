# Sparse routing and stable identities — P2 research prototype

Capacity milestone: [sound-and-routing.md](sound-and-routing.md). The regression file added alongside this prototype is `tests/sparse-routing-capacity.test.mjs`.

**Status: isolated research prototype.** `packages/routes/sparse-prototype.mjs` is pure, synthetic and deliberately **not imported by any production module**. The live fixed 8×8 matrix in [studio.mjs](../packages/routes/studio.mjs) (`limits = { inputs: 8, outputs: 8, scenes: 24 }`), the DSP in [apps/native](../apps/native/), device mapping and scene formats are untouched by this work. Nothing here opens a device, renders audio, touches a session file or reaches the network. There is **no claim of 128 real audio channels** anywhere in this document.

## Why this exists

The P2 row of [sound-and-routing.md](sound-and-routing.md) asks to separate stable channel identities and sparse routing from the fixed matrix, measure synthetic 16, 32, 64 and 128 channel scenarios, bound resource use and preserve mute, stop and rollback under load. This prototype isolates exactly that question so the answers can be read, challenged and measured before anything approaches the live mixer.

## Design

- **Stable identities.** Every channel gets an id (`c1`, `c2`, …) from a monotonic serial that never restarts and never reuses an id. Display order (`reorderChannels`), labels (`renameChannel`) and synthetic bindings (`reassignChannel`) are orthogonal to identity: none of them changes an id, and a removed channel's id is retired forever.
- **Sparse edges.** A route is one configured edge per `input → output` pair, stored in a map keyed `from>to`. Adding an edge inspects exactly its own key slot and one incremental fan-in counter — it never scans the edge list and never materialises an `inputs × outputs` matrix.
- **Explicit budgets.** Each tier fixes channel counts, an edge budget, a per-output fan-in cap and a rollback depth. Every over-budget request is refused with a `RouteError` code before anything is copied; the caller's state stays byte-for-byte intact.
- **Deterministic snapshots.** `snapshot` returns the canonical whole state (channels sorted by id, edges sorted by key, deep frozen). The same operation sequence always serializes to the same bytes. `restore` rebuilds a state only from a fully validated record — one bad field rejects the record whole, including dangling endpoints, duplicate keys, out-of-range gains and fan-in mismatches.
- **Bounded rollback.** `createRollback` keeps a stack whose depth is the tier's `history` budget; pushing past it and popping an empty stack are both refused.
- **Synthetic gates.** Routers start **stopped**, mirroring the live rule that Studio opens with no running mix. `levels` and `summarize` report gate reasons using the same vocabulary as [mix.mjs](../packages/routes/mix.mjs) (`stopped`, `disconnected`, `muted`, `sendOff`, `busMuted`, `open`). A `level` value is a configured send multiplier (`10^(gain/20)`), never a measurement and never proof of sound at a destination. Configured and open counts are always reported separately.

## Budget table

| Tier | Inputs | Outputs | Fan-in per output | Edge budget | Dense cells (`I×O`) | Budget vs dense | Rollback depth |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 16 | 16 | 16 | 8 | 128 | 256 | ½ | 4 |
| 32 | 32 | 32 | 8 | 256 | 1024 | ¼ | 6 |
| 64 | 64 | 64 | 8 | 512 | 4096 | ⅛ | 8 |
| 128 | 128 | 128 | 8 | 1024 | 16384 | 1/16 | 10 |

The edge budget equals `outputs × fanIn`, so it stays strictly below the dense cell count at every tier and the gap widens with scale. The fan-in cap of 8 sources per destination is a heuristic constant, not a user setting.

## API overview

`createRouter(tier)` · `addChannel` · `removeChannel` · `renameChannel` · `reassignChannel` · `reorderChannels` · `connect` · `disconnect` · `setEdge` · `setMuted` · `stop` · `start` · `levels` · `summarize` · `snapshot` · `restore` · `createRollback` · `edgeKey` · `tiers` · `RouteError`.

Every mutator returns a new frozen-free plain state and leaves the input state untouched; rejections throw before any copy happens.

## Verification

Regressions live in `tests/sparse-routing-capacity.test.mjs` (7 sequential tests, no timing assertions, no devices):

1. Budget table shape; unknown tiers refused.
2. Stable ids across reorder, relabel, reassign; retired ids never reused; reassignment cannot smuggle device-like targets.
3. Duplicate, dangling, reversed, self, gain and order rejections leave the state byte-for-byte intact; a disconnected pair may be reconfigured.
4. Fan-in and channel budgets at every tier; removal frees exactly its edges; a fresh id refills; rollback depth is bounded and enforced.
5. Identical sequences serialize identically; JSON round trip; step-by-step rollback to the exact baseline; nine tampered records rejected whole.
6. Started-stopped behaviour; mute, send-off, disable, bus-mute and stop gates; stop never removes configuration; start restores exactly the previous gates.
7. Operation growth: build edge work equals the budget exactly (one key-slot inspection per edge), sweeps touch each configured edge once, the filled 128 snapshot stays under 200 KB, and a deterministic edit cycle at tier 128 rolls back exactly.

## Benchmark method

- **Host:** Linux 7.3.9 (Fedora 44) x86_64, Node v24.22.3, single sequential process, no audio stack, no browser, no GPU work. About 5 GiB RAM was available; every scenario below stays far below that.
- **Scenario per tier:** full roster (tier inputs + tier outputs), then connect the first 8 inputs to every output — exactly the edge budget — then one `summarize` sweep over all edges.
- **Timing:** `process.hrtime.bigint()` around build and sweep, `global.gc()` before each of 5 iterations (`node --expose-gc`), median reported. Heap delta is `heapUsed` after the iteration minus before it, so it includes copy-on-write garbage from intermediate states.
- **Regression command:** `node --test tests/sparse-routing-capacity.test.mjs` (about 0.3 s). The full suite `node --test tests/*.test.mjs` stays under 0.6 s.

## Results (median of 5 runs)

| Tier | Build ms | Sweep ms | Applied ops (`rev`) | Build `edgeScans` | Build `channelScans` | Sweep scans | Full snapshot | Peak heap Δ |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 16 | 2.49 | 0.083 | 160 | 128 | 4 592 | 128 edges, 16 ch | 10 986 B | 430 KB |
| 32 | 3.67 | 0.052 | 320 | 256 | 18 400 | 256 edges, 32 ch | 21 771 B | 1 365 KB |
| 64 | 23.68 | 0.162 | 640 | 512 | 73 664 | 512 edges, 64 ch | 43 891 B | 6 442 KB |
| 128 | 102.7 | 0.304 | 1280 | 1024 | 294 784 | 1024 edges, 128 ch | 89 031 B | 30 955 KB |

Readings:

- **Edge work is linear in configured edges.** Build `edgeScans` equals the budget exactly (256 → 512 → 1024 → … doubling with the tier), and one sweep touches each edge once. The dense cell count would quadruple per tier (256 → 1024 → 4096 → 16 384); the prototype never touches cells, only configured edges.
- **Channel validation is the honest cost.** Every mutator validates against a channel index, so build `channelScans` grows roughly fourfold per doubling (≈ O(C²) overall). At tier 128 that is still about 295 k scans inside ~103 ms.
- **Memory stays bounded.** The full canonical state at tier 128 serializes to 87 KB; peak heap delta including intermediate garbage is ~30 MB, an order of magnitude below the available RAM. No dense matrix is ever allocated.
- **Stop costs nothing and removes nothing.** A stop flips one gate; configured edges, ids and rollback anchors survive it untouched (asserted in test 6 and in the tier-128 edit cycle of test 7).

Reproduce with the throwaway script below (run from a checkout with `node --expose-gc`):

```js
import { addChannel, connect, createRouter, snapshot, start, summarize, tiers }
  from './packages/routes/sparse-prototype.mjs';
const ITER = 5;
const median = runs => runs.slice().sort((a, b) => a - b)[Math.floor(runs.length / 2)];
for (const tier of [16, 32, 64, 128]) {
  const fills = [], sweeps = [];
  let note = null;
  for (let i = 0; i < ITER; i++) {
    global.gc?.();
    const heap0 = process.memoryUsage().heapUsed;
    const t0 = process.hrtime.bigint();
    let state = createRouter(tier);
    const inputs = [], outputs = [];
    for (let k = 0; k < tier; k++) { state = addChannel(state, 'input', 'in' + k); inputs.push(state.channels.at(-1).id); }
    for (let k = 0; k < tier; k++) { state = addChannel(state, 'output', 'out' + k); outputs.push(state.channels.at(-1).id); }
    for (const output of outputs) for (let k = 0; k < tiers[tier].fanIn; k++) state = connect(state, inputs[k], output);
    const t1 = process.hrtime.bigint();
    const report = summarize(start(state));
    const t2 = process.hrtime.bigint();
    fills.push(Number(t1 - t0) / 1e6);
    sweeps.push(Number(t2 - t1) / 1e6);
    note = { rev: state.rev, edgeScans: state.metrics.edgeScans,
      bytes: JSON.stringify(snapshot(state)).length,
      heapKB: Math.round((process.memoryUsage().heapUsed - heap0) / 1024) };
  }
  console.log(tier, median(fills).toFixed(2), 'ms build,', median(sweeps).toFixed(3), 'ms sweep,', JSON.stringify(note));
}
```

### Constrained host run · 受限宿主复测（2027-01-01）

The original measurements above ran on an unconstrained host. This follow-up
re-ran the same synthetic scenario from an SN580 worktree under the kernel
cgroup limits used for routine verification on this machine:

- **Runner:** `systemd-run --user --scope -p MemoryMax=384M -p MemorySwapMax=0 -p TasksMax=48`,
  `NODE_OPTIONS=--max-old-space-size=192`, `timeout 29`, Node v24.22.3,
  Linux 7.3.9 (Fedora 44) x86_64, one sequential process, no browser, audio
  stack, GPU or npm install.
- **Kernel limits confirmed inside the scope:** `memory.max = 402653184`
  (384 MiB), `memory.swap.max = 0`, `pids.max = 48`.

| Tier | Build ms (median of 5) | Sweep ms (median of 5) | Peak heap Δ | Full snapshot | Open edges |
| --- | ---: | ---: | ---: | ---: | ---: |
| 16 | 1.58 | 0.060 | 414 KB | 10 986 B | 128 |
| 32 | 3.10 | 0.044 | 797 KB | 21 771 B | 256 |
| 64 | 20.64 | 0.209 | 642 KB | 43 891 B | 512 |
| 128 | 143.04 | 0.338 | 12 622 KB | 89 031 B | 1024 |

The whole 16/32/64/128 benchmark process finished in 0.95 s with **75.8 MiB
RSS** and 12.4 MiB `heapUsed` reported inside the 384 MiB scope — it completed
without OOM, swap or task-limit pressure. The sparse regression file passed
7 / 0 in 0.51 s, the rebased full Node suite (`tests/*.test.mjs`) passed
515 / 0 in 6.6 s, and `node scripts/check.mjs` reviewed 490 files clean.
Build `edgeScans` still equals the budget exactly (128 / 256 / 512 / 1024)
and a sweep still touches each configured edge once. These remain synthetic
state measurements, not a real-channel audio, DSP or device claim.

## Before / after evidence

| | Before (base `f9c4270`) | After (this branch) |
| --- | --- | --- |
| `node --test tests/*.test.mjs` | 246 pass / 0 fail, ~0.56 s (clean worktree at the base commit) | 253 pass / 0 fail, ~0.52 s (246 unchanged + 7 new) |
| Rebased on `9c35e2d` (2027-01-01) | 508 pass / 0 fail (without the 7 new tests) | 515 pass / 0 fail, 6.6 s under the 384 MiB / 48 PID / 29 s scope |
| Production modules changed | — | none; `git diff --stat f9c4270..HEAD` shows three added files only |
| Live 8×8 limits | `{ inputs: 8, outputs: 8, scenes: 24 }` | identical; `studio.mjs` untouched |
| Prototype imports | — | none; only the new test file imports `sparse-prototype.mjs` |

## Known gaps

- **No audio anywhere.** Levels are configured send multipliers. Mute, stop and rollback behaviour here is state behaviour, not verified delivery at a receiver; the live layer keeps that distinction too.
- **No integration.** Nothing renders the prototype in the console or Studio canvas, no scene persistence, no migration between tiers, no Hydra interaction and no recording taps. Those are follow-up decisions, not omissions by accident.
- **Heuristic budgets.** Fan-in 8 and the edge budget are constants in one table. Real workloads may want per-output weights, bus chains or effect returns, which this prototype does not model.
- **Validation cost.** Per-operation channel indexing makes build cost O(C) per operation (≈ O(C²) overall). Structural sharing or an incremental index would fix it; that is an optimisation decision to make with measurements, not now.
- **Copy-on-write state.** Each mutation copies the whole record, so heap deltas include intermediate garbage. Fine at 128 channels; unmeasured beyond that.
- **Single process, sequential.** No concurrency, endurance, frame-pressure or multi-process stress was run — deliberately, per the task scope and host limits.
- **Dense column is arithmetic.** The `I×O` figures are cell counts, not a measured dense matrix; the live product remains a fixed 8×8 and this prototype does not widen it.
