# Windows session cost and endurance

[中文](session-cost.zh-CN.md) · [Verification](verification.md#desktop-checks) · [Engineering targets](principles.md)

The [optional benchmark](../tests/desktop/session_bench.cpp) links the portable Studio bridge to two synthetic inputs and two in-memory outputs. It never opens a microphone, enumerates system endpoints or sends commands to a running copy of Studio. Each output receives one known stereo signal. A wrong final sample after warmup, missing active meters, hidden meter delivery, an unexpected stop or a timer still running after stop fails the check.

## Short comparison

Use a Windows x64 Release build from each clean revision. The target is excluded from the default build and CTest. Run one process at a time.

```powershell
cmake -S apps/windows -B .private/session-cost -A x64 -DFW_DESKTOP=OFF
cmake --build .private/session-cost --config Release --parallel 1 --target fw_session_bench
$bench = '.private/session-cost/Release/fw_session_bench.exe'
& $bench --phase-seconds 2
& $bench --phase-seconds 2 --no-exchange
& $bench --phase-seconds 2 --batch
```

The three rows cover normal bridge polling, hidden polling and a return to normal. The bridge chooses its own interval. The default backend advertises exchange support but makes no swap. `--no-exchange` models a backend without that capability. A local timer waits 10 ms before each block. `--batch` amortizes wakeups over sixteen blocks per wait and accepts at most five seconds per phase. Use it only to compare dispatch overhead.

Alternate the baseline and candidate in both orders. Keep output routes, compiler, power mode and inputs identical. Record the median and range across at least five runs. Compare like modes. A single busy desktop sample can easily reverse the result.

- `cycles_per_block` includes the whole test process, including the bridge poller. Windows CPU time is coarse, particularly over short intervals. Cycles vary with the scheduler and processor. Neither counter measures the CPU percentage of the installed application.
- Block times cover service between two waits at 48 kHz and 480 frames. The histogram uses 0.25 µs bins capped at 10 ms. The maximum and number of blocks at or above 10 ms are separate. The test checks one stereo frame per output block. Use the [swap tests](../tests/desktop/swap_tests.cpp) for full continuity checks.
- Compare private memory and working set in bytes, handles during the three phases and handles before start and after stop. Hidden polling should emit no meter packets. A synthetic process does not include WebView rendering, drivers or sound sent to a physical endpoint.

## Partial cuts with high-pass enabled

The [return tests](../tests/desktop/return_tests.cpp) queue a pulse immediately before a device swap and a send reopening. They compare the other output sample for sample with an uninterrupted mix. Run them with high-pass alone and with the gate and compressor. A second test compares eight independently switched outputs against eight single-output renders, including a simultaneous reopen, filter bypass, disconnect and recovery.

With high-pass off or only one open send, a new session reserves no extra input history. For an input with multiple high-passed sends, each additional simultaneous destination can require one more history (65,640 bytes in the Windows x64 Release test). Only diverging histories need extra filtering. Six sends reopened together can use one fresh history. The controller keeps allocated slots for reuse until stop. The worst case is seven per input, 56 total. A changed gate or compressor envelope can keep the paths distinct for longer. The standard 2×2 timing above uses one route per input, so it does not measure that case.

## Isolated endurance and game checks

Use a dedicated machine with no active user session. Start with 600 seconds per phase for a 30-minute run. Use 28,800 per phase for 24 hours or 201,600 for seven days. Standard error reports elapsed time, private memory, working set, handles and cumulative CPU time every minute. Capture it separately from the CSV. Compare like phases after warmup and repeat any persistent growth. Keep raw traces private. Record actual elapsed time and restart after an interruption.

For interference checks, repeat a fixed, local scene in the same game or build task alone and with each revision. Use the same resolution, graphics settings, power policy and frame cap. Separate CPU-heavy and GPU-heavy scenes. Compare P99 frame time, total build time, missed blocks and mute response. Measure the full desktop process tree, GPU, disk writes, thread count and wakeups separately on the isolated host. The synthetic run cannot establish hardware dropout rate, game frame pacing or continuous-use reliability by itself.
