# Sparse execution cost measurement

[Verification](verification.md) · [Roadmap](sound-and-routing.md)

This page records one lightweight, device-free measurement of the
[sparse execution core](../apps/native/audio/sparse_execution.hpp)
(`fw::sparse_exec::Executor`). It is **not** a production real-time
test and makes **no real-time or throughput guarantee**: the numbers
below are wall-time observations from one run on one machine, for
comparison between tiers and between methods only. Re-run the bench
on the target machine before drawing any conclusion.

## Method

The bench is `tests/desktop/sparse_execution_bench.cpp`, built as the
`EXCLUDE_FROM_ALL` target `fw_sparse_execution_bench`. It is not part
of default builds and has no CTest entry, so it adds no CI burden.

- Scenario per tier (16 / 32 / 64 / 128): full roster, maximum legal
  edges (first 8 inputs to every output, fan-in 8), 480-frame blocks
  at an assumed 48 kHz, fixed-seed (20270102) splitmix64 synthetic
  inputs in [-0.5, 0.5). No devices, no network, no recording.
- Single process: 3 warmup + 8 measured iterations per measurement.
- **Timing boundary:** the timed region contains only the `Executor`
  call itself (`install` or `process`). Success, finiteness and
  checksum verification run after the stopwatch on every iteration
  and abort the run on failure. Reported times are therefore the
  kernel calls, not kernel-plus-verification composites.
- Also reported, untimed unless stated: actual `sizeof(Executor)` /
  `sizeof(Ticket)` and heap buffer sizes; a dense-reference
  comparison (1 block per tier, bit-for-bit); stop/mute control
  checks; and timed alias / non-finite rejections, each verified to
  leave outputs byte-identical.

## Results — Release, one run

Machine and conditions (no private information): Fedora Linux 44,
x86_64, AMD Ryzen 9 9950X3D, GCC 16.2.1, CMake 4.3.0, Ninja,
`CMAKE_BUILD_TYPE=Release` (`-O3 -DNDEBUG`), 64-bit pointers.

| Tier | Edges | Edge-frames | Executor / buffers | Install median (range) | Process median (range) |
|---|---|---|---|---|---|
| 16 | 128 | 61,440 | 13,384 B / 61,440 B in + 61,440 B out | 6.41 µs (6.38–6.89 µs) | 32.36 µs (32.31–32.63 µs) |
| 32 | 256 | 122,880 | 13,384 B / 122,880 B + 122,880 B | 19.12 µs (18.97–20.33 µs) | 63.52 µs (63.40–69.24 µs) |
| 64 | 512 | 245,760 | 13,384 B / 245,760 B + 245,760 B | 59.92 µs (57.59–75.29 µs) | 133.50 µs (132.65–186.55 µs) |
| 128 | 1024 | 491,520 | 13,384 B / 491,520 B + 491,520 B | 227.42 µs (213.97–237.63 µs) | 287.44 µs (275.42–300.71 µs) |

Rejection medians in the same run: alias 11.33 / 22.80 / 46.42 /
95.99 µs; non-finite 0.15 / 0.43 / 1.57 / 6.11 µs (tiers 16/32/64/128).

## Distinguishing kernel values from the earlier composite

The first bench run (commit `f28eeec`) timed `process()` **plus**
the `allFinite` scan and checksum verification inside the same
lambda. Its process medians were 39 / 79 / 162 / 332 µs — those are
**end-to-end composites, not kernel costs**, and should not be quoted
as `process()` time. The values in the table above are the
separated kernel-only measurements. The dense-reference, stop/mute
and precheck verifications are unchanged in both runs.

## Limits

- One run, one machine, one process: no variability across runs,
  machines, CPU frequency states or competing workloads is claimed.
- `install` is a control-thread operation; its times say nothing
  about audio-thread deadlines. `process` includes its prechecks
  (ticket, roster, finiteness, float peak envelope, aliasing) but
  excludes verification, dense reference and control handling.
- The production 8×8 matrix, limiter and hosts are untouched by
  this measurement. Longer endurance, background-use and real-device
  behaviour remain unmeasured here.
