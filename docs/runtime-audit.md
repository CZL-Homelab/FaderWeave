# Runtime audit and measurements

[简体中文](runtime-audit.zh-CN.md) · [Principles](principles.md) · [Verification](verification.md)

The clearest gains came from reducing repeated mixer work, skipping hidden meter updates and releasing graph animations when the view closes. Treat game frame times, endpoint latency and long-term memory trends as separate measurements.

## Scope

Baseline `5463f7c`. Candidate Git trees were `apps 4b76c754b6`, `packages 45cd3df529` and `services b028bc34e2`. The review covered desktop hosts, mixing, effects, recording, routing, the console and graph, phone controls, the Hydra observer and local services. It focused on per-block and per-frame work, queue limits, cancellation and teardown. Platform paths were reviewed in source and exercised with test doubles.

The two builds ran sequentially in alternating order on the same Windows x64 machine with the same toolchain. Tests used generated input, headless pages, isolated profiles and loopback connections. They left audio devices, system shortcuts and settings untouched. No game or rendering load was added.

## Mixer and effects

MSVC 19.44 x64 Release, 48 kHz, 8 inputs × 8 outputs, 480 frames or 10 ms per block. Each mixer run reports the median time per block across seven repetitions of 64 warmup and 1,000 timed blocks. The table shows medians over five paired runs. The drift case improved in only three pairs, so that gain is uncertain.

| Scene | Baseline µs/block | Candidate µs/block | Change | Faster pairs |
| --- | ---: | ---: | ---: | ---: |
| Muted | 23.06 | 14.28 | −38.1% | 5/5 |
| Sparse | 33.68 | 25.15 | −25.3% | 4/5 |
| Full | 47.31 | 32.64 | −31.0% | 5/5 |
| Full + input processing | 130.96 | 117.16 | −10.5% | 4/5 |
| Full + clock drift | 129.67 | 116.47 | −10.2% | 3/5 |

Each effects run used 100 warmup and 500 timed blocks. Each percentile is the median of five per-run values in µs/block, baseline → candidate. The last column reports the worst per-run P99.

| Effects | P50 | P95 | P99 | Worst P99 |
| --- | ---: | ---: | ---: | ---: |
| Dry | 47.9 → 31.7 | 95.6 → 38.2 | 127.5 → 81.4 | 191.4 → 92.6 |
| Voice + master, 8 nodes | 171.0 → 126.9 | 316.9 → 202.1 | 470.9 → 369.3 | 548.9 → 399.0 |
| Full, 64 nodes | 923.2 → 827.2 | 1539.7 → 1356.9 | 2584.6 → 1925.2 | 2826.3 → 2415.6 |
| 64 three-band denoisers | 1261.7 → 691.1 | 1569.1 → 959.4 | 1760.4 → 1049.5 | 2360.8 → 1156.4 |

All nine scenarios retained their respective checksums across all runs with zero unexpected resyncs. Plain inputs still sanitize nonfinite and out-of-range samples. Constant sends at integer positions process pairs of frames on SSE2 targets. Odd tails, scalar fallback, gain ramps and drift correction remain covered. Above the noise threshold ceiling the weight is already saturated, so the denoiser skips that calculation while preserving learning and smoothing.

## UI process measurements

Headless Chrome at 1440 × 900, three alternating pairs, fresh profiles. Values are medians across all seven processes reported by each test browser. CPU time is summed per elapsed second. Private memory and handles are summed at the end of each interval. After 1.1 seconds in each state we sampled for about 4.2 seconds. We opened the rehearsal graph, switched to the mixer and sent nine stereo readings every 40 ms, even when simulating a hidden page with a visibility event. These results include browser overhead and exclude the native host and engine.

| Scenario | CPU ms/s | Private MiB | Handles |
| --- | ---: | ---: | ---: |
| Stopped just after startup | 10.73 → 11.50 | 332.55 → 341.53 | 3604 → 3577 |
| Constant readings | 261.26 → 149.40 | 398.50 → 391.12 | 3674 → 3695 |
| Changing readings | 345.79 → 251.90 | 356.14 → 351.18 | 3692 → 3697 |
| Hidden, readings still changing | 129.19 → 5.06 | 347.68 → 341.76 | 3686 → 3691 |

Private memory shortly after startup increased by 8.98 MiB. For a follow-up we left three fresh pairs stopped for 14 seconds before sampling for about 10.15 seconds. Median private memory was 333.47 → 334.13 MiB, CPU ms/s 1.00 → 1.10 and handles 3597 → 3602. After forced collection both versions had 999 DOM nodes and the candidate page used 6,528 more JS heap bytes. We found no savings at settled idle. Short snapshots cannot establish a growth trend.

A separate virtual clock warmed up 125 frames and measured 250. Unchanged left and right meter style writes fell from 4,500 to zero. Changing meters still produced all 4,500 writes. Hidden main-page DOM mutations fell from 500 to zero. On return, stale values clear until fresh readings arrive. The pad and phone can still receive levels and diagnostics continue accumulating.

## Resource lifetime and code structure

- **Graph.** A cached reference and infinite animations kept removed lights reachable. Redraw, hide and unmount now cancel the animations. In each of three runs we switched back to the mixer and forced three collections. Weak references could still reach 3/3 old targets before and 0/3 after.
- **Audio backend.** Stopping retained the last backend until restart or exit. The fake backend reproduced this on its first stop. The session now releases it after joining the worker. Tests count destructors on stop, cancelled open and failure. This retention was bounded to the last backend.
- **Routes.** Compute solo once per pass and the gate once per input. Trace, sends and the control pad share one decision path. On Node 24 with all 64 sends enabled, we varied gain and mute, warmed up 1,500 calls and measured five rounds of 4,500 calls each. Median round means fell from 7.21 to 4.14 µs per plan and from 13.03 to 4.96 µs per pad projection. Traces, warnings, plans and projections matched across 512 seeded random configurations.
- **Optional read-only service.** The reader pauses when output fills. With a one-byte high-water mark on an in-memory stream, stalling the first write reduced submitted replies from 512 to one and buffered data from 19,858 to 37 bytes. Both delivered all replies in order after draining. Actual buffering depends on the stream. [MCP requests](mcp.md) now have a 128 KiB line limit. One oversized line returns one error and processing resumes on the next line.

## Reproduction and limits

Follow the [desktop checks](verification.md#desktop-checks) to build Release and run `fw_mixer_bench`, `fw_effects_bench` and CTest in separate checkouts. For DOM counts, use Node 24, `npm ci --ignore-scripts` and `node tests/desktop/browser.mjs --meter-bench`. Copy only the candidate's `tests/desktop/browser.mjs` and `tests/desktop/meter_checks.mjs` onto the baseline for this comparison. Use `npm run check` and `npm run test:studio` for regression checks. Process sampling, randomized comparisons and the slow-reader experiment were separate measurements.

The extended clock test advanced 4,492,800,000 frames, crossing the 32-bit boundary at ±200 ppm with zero drift resyncs. That simulates 26 hours in about 29 seconds of wall time. Long-running resource trends, competing foreground loads, power, GPU use, wakeups, physical disk writes, maximum block time and missed deadlines still need isolated measurements. This run cannot establish leak-free continuous operation, game frame times or hardware latency.
