# FaderWeave engineering principles

[简体中文](principles.zh-CN.md) · [Home](../README.md) · [Architecture](architecture.md) · [Verification](verification.md) · [Contributing](../CONTRIBUTING.md)

**Put performance first. Optimize end to end. Stay reliable. Deliver complete workflows.**

Design FaderWeave as a utility people can leave running from login to shutdown, 24 hours a day, seven days a week. Someone gaming, compiling, rendering or taking a call should be able to forget the mixer is there. When they hit mute, it must respond and silence only the selected source.

These goals apply across platforms and releases. Users choose whether to leave the app running. Launch, import and scene recall leave the mix stopped. Review assignments before opening devices. Limit uptime claims to the duration and environment actually tested.

## How to make trade-offs

| Principle | What it means for a change |
| --- | --- |
| **Performance first** | Leave CPU, GPU and memory for foreground work. Meet audio deadlines and keep mute and stop responsive. Under pressure, reduce visualization updates first, then pause decorative animations. Keep warnings, control acknowledgments and the processing the user chose. |
| **Optimize end to end** | Measure a baseline, locate the bottleneck and repeat with identical inputs. Count renderer processes, wakeups, disk writes and resources left after shutdown. Check slow blocks, frame hitches and long-term growth even when the average improves. |
| **Stay reliable** | Plan for disconnection, slow storage, suspend and resume, repeated starts and overload. Contain failures, explain them and provide a way back. Preserve mute, routing, consent and recording integrity through every optimization. |
| **Complete workflows** | People should be able to find, configure, verify, undo and safely disable a feature, and recover when it fails. Start optional work on demand. Release dedicated resources on disable. Document platform limits. |

**Protect where sound goes and who controls it.** For example, check headroom before adding an expensive effect to a stream bus. If the proposed chain exceeds its budget, keep the working mix, explain the limit and offer a lighter option. Never silently increase buffers, change quality, bypass effects, unmute or switch devices.

## Bound the cost of staying open

- **Bound work on the audio path.** Validate graphs, prepare resources and allocate buffers before rendering. Keep block processing independent of UI, network, file and logging delays and unbounded lock waits. Specify capacity, overflow behavior and cleanup for each queue. Meters can show the latest value. Report failed controls. A full recording queue ends that take with a warning while mixing continues.
- **Stop painting hidden views.** Target zero meter paints for a hidden window. A visible control pad, [quick panel](quick-panel.md) or phone can subscribe to the data it needs. Keep the active mix, authorized shortcuts and essential status notifications working in the tray. Clear stale readings and request fresh state on return.
- **Give every resource an owner.** Identify who starts, stops and releases threads, timers, subscriptions, devices, caches and files. Cover failure, cancellation and disconnection as well as normal exit. Bound log size, caches and retry rates. Stop affected processing and request review when device identity is uncertain.
- **Maintain each rule in one place.** Put shared audio behavior in the [native core](../apps/native/), OS differences in backends and renderer access to the host in [one module](../apps/studio/host.mjs). Share control rules across mixer, graph, shortcuts and remote while retaining independent validation at the native boundary. Reproduce bugs with a test first. Make small changes, remove superseded branches and explain the problem each new dependency, thread or abstraction solves.

## Keep the code easy to change

Consider adding one more level meter. Reuse the existing readings and subscription. Combine updates for visible windows. A new capture stream, another copy of mute logic or a permanent timer for each new display adds cost and more ways to fail.

Make capture, signal processing, state validation and display independently testable. Document each module’s inputs, outputs, failure modes and resource ownership. Ask whether a reviewer could remove the feature, replace one platform implementation or reproduce a defect with a small test. Keep the benchmark and rationale for complex optimizations. Prefer the simpler implementation when the benefit cannot be reproduced.

## Evidence for review

These are targets and suggested experiments. Pick scenarios affected by the change. Documentation edits require no endurance run. Start with [synthetic signals](virtual-testing.md) and the [scripted backend](../tests/desktop/backend_tests.cpp). Isolate load and endurance tests. Real devices need separate authorization. Publish sanitized aggregates only.

| Scenario | What to check |
| --- | --- |
| Startup, idle and tray | Separate cold start to usable controls, idle with audio stopped, mixing in the tray and the visible graph. Report CPU time per minute for the process tree, memory, GPU, wakeups and disk writes. Check for extra background work with optional features off. |
| Audio headroom | Use the [effects benchmark](sound-and-routing.md) at 48 kHz, 8 × 8 and 480 frames per block. Each block lasts 10 ms. Report the median and worst P99 across five runs. Target a P99 under 2.5 ms for voice plus master and under 5 ms for the standard 64-node graph. Also collect maxima, deadline misses, checksums and resyncs. Measure end-to-end latency separately. |
| Busy games and work | Replay the same foreground task alone, with a baseline build and with the candidate. Alternate the order of the two builds. Cover CPU and GPU contention separately. Measure P99 frame time for games and elapsed time for builds or renders. Track mute acknowledgment latency, dropouts and unexpected resyncs alongside them. Target zero steady-state dropouts and unexpected resyncs. |
| Endurance | Start with a 30-minute check, then run affected background paths for 24 hours. Extend to seven continuous days when evaluating 24/7 use. After warmup, sample at fixed intervals. Compare memory, handles or file descriptors, threads and queue depth in the same state. Investigate sustained growth, hangs and busy loops. Report elapsed time and interruptions. Restart the clock after a restart. |
| Faults and recovery | Cycle start and stop, show and hide, and reconnect. Inject device loss, blocked writes and stale commands. Simulate suspend and resume. Check for misrouting, unexpected unmute and replay of old audio. Muting one mic must leave music and other sends on their routes. Verify cleanup and the next start. |

Use the same host, Release options, sample rate, buffers, inputs and routes. Report baseline and candidate commits, workload, repetitions, variability and gaps. Call differences within run-to-run noise inconclusive. The [26-hour clock simulation](verification.md#desktop-checks) checks arithmetic across a counter boundary. Report actual wall-clock uptime separately. Verify round-trip latency and sound at the receiving end [on hardware](verification.md#hardware-checklist).

**Answer three questions before merging.** What does the user gain? What does it cost when enabled and disabled? How do we recover from overload, failure or undo? Fix mute leaks, misrouting, crashes, unbounded growth and reproducible new dropouts first. Explain other repeatable regressions, trade-offs and rollback. Mark missing evidence as unverified.
