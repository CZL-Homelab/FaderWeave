# Two-tap echo preview

[简体中文](voice-echo.zh-CN.md) · [Shared reverb](voice-room.md) · [Listener submixes](listener-submix.md) · [Sound and routing](sound-and-routing.md)

With the mixer stopped, choose **Interview → Submix · Compare A/B → B trial → Independent submix**. Pick a listener, enable **Two-tap echo**, set voice sends and adjust each delay and feedback. Choose **Lock & match**. The result lists the voices used, timings, feedback and wet sample peak before the bus. Reverb and echo have independent switches. Switching listeners retains their drafts. Reset clears one draft and closing the comparison clears all drafts.

**Off by default. These sends affect only the selected listener’s synthetic B copy.** The silent preview measures three seconds after 500 ms of warmup. Dry and A stay unchanged before matching. All three trims can change. Long echoes can extend beyond the measurement window. This preview stays out of scenes, live routing, recording, macros and phone controls.

For a running mix, add [Two-tap echo](node-studio.md#live-echo-and-short-convolution) to a send or a bus in the FX canvas. That independent node starts at 20% wet and can be saved in a scene. The preview uses the same instruction at 100% wet with its own voice sends and history.

## Two independent delay lines

| Tap | Initial time | Initial feedback | Fixed trim | Direction |
| --- | ---: | ---: | ---: | --- |
| Same | 120 ms | 30% | −9 dB | Left to left, right to right |
| Swap | 210 ms | 15% | −15 dB | Left to right, right to left |

- The [echo plan](../apps/native/audio/ambience.cpp) uses one [two-tap instruction](../apps/native/audio/effects.cpp). Both delays read the same voice sum in parallel at 100% wet. Only the second return swaps channels. Its repeats stay on that side. There is no cross-feedback. Each time ranges from 20 to 500 ms. Each feedback control ranges from 0 to 45%. Zero leaves a single reflection.
- Each successive reflection has the preceding amplitude times its tap’s feedback. Relative to the summed echo input, the worst coherent per-channel absolute gain bound is `(10^(-9/20) + 10^(-15/20)) / (1 − 0.45) ≈ 0.968439`. This covers the echo return alone. Combining voices, dry audio, reverb and bus processing can still trigger limiting.
- Echo sends start at −12 dB per voice. The range is −60 to 0 dB, with −60 off. **Post B fader** follows B and send inserts. **Pre B fader** keeps the effective A send, undoing only the linear B adjustment while retaining upstream processing, pan and the opening ramp. A voice with a send insert cannot use pre-fader mode. Mute, Solo, disconnection and either fader at −60 dB take priority.
- Echo and room select voices, store history and measure peaks independently. Both returns join one dry contribution before bus effects and the −1 dBFS sample limiter. Neither wet signal drives ducking. Echo adds zero direct-path latency. Optional A2 true-peak protection still compensates 240 frames separately.
- Each listener has a private render. A1 and A2 can use three voices. The phone can use the host and tablet, and the tablet can use the host and phone. OBS, the player and guest self cannot feed the corresponding returns. Muting a contributor, a discontinuity or a close/reopen within one block clears the affected return, potentially cutting other voices’ tails there. Edits invalidate old results. Unknown bus links, missing eligible voices, invalid parameters and exhausted histories block the preview.

## Synthetic checks

Windows x64, MSVC Release, 2026-12-29, 48 kHz. All inputs were generated in memory.

- [Impulse tests](../tests/desktop/echo_tests.cpp) injected a unit pulse on each side separately with a 0.5 route coefficient. Excluding the existing 960-frame FIFO, default same and swapped first peaks fell at 5,760 and 10,080 frames with amplitudes 0.177406698 and 0.088913970. The repeats measured 0.053222012 and 0.013337096. Additional pairs of 500 / 20 ms, 20 / 20 ms and 37 / 79 ms covered zero, asymmetric and maximum feedback. All eight cases checked timing, direction, decay and silence between reflections over 144,000 frames each, with maximum absolute error below 0.000001.
- With both taps at 20 ms and 45% feedback a coherent stereo step yielded wet gain 0.968438745. The last block after release fell below 0.0000001 in amplitude. Lowering B by 12 dB yielded wet peaks of 0.177406698 pre-fader and 0.044562548 post-fader. With both returns enabled the per-sample sum matched room-only plus echo-only minus dry within 0.000001, with an identical direct impulse.
- [Guest tests](../tests/desktop/ducking_tests.cpp) varied one guest with the other voices and player held fixed. Output pull order rotated under bypass, broadband ducking and 500 Hz dynamic EQ. Each guest alone could drive the programme limiter. With echo enabled the guests’ own monitors stayed byte-identical for 475,200 stereo frames including release. Programme and peer changed as expected. Varying only OBS left 158,400 frames identical across the two guest returns.
- [Parallel-return comparisons](../tests/desktop/ambience_tests.cpp) forced self and OBS sends open. Dry, A and B stayed identical across 864,000 frames. A2 with both returns, EQ and true-peak protection measured −4.02 dBTP after matching. Five [bridge selections](../tests/desktop/audition_tests.cpp) with echo enabled preserved 720,000 stereo frames byte for byte across the four recorder taps. No recording started.

## Resources and timing

The integrated 0.10 preview packs both delays into a single history slot. Room with pre-delay and echo together use three of the existing eight slots. A controller occupies 4,008 bytes on Windows x64. The [comparison test](../tests/desktop/echo_tests.cpp) checks 108,000 stereo frames against the original four-node plan with absolute error below 0.000001 per channel.

### Original four-node benchmark

These figures describe the echo build at `1a48b6b`. The [short IR trial](voice-ir.md) adds a third optional return and repeats the timing and isolation checks.

The [single-listener B benchmark](../tests/desktop/ambience_tests.cpp) keeps 500 Hz dynamic EQ on and A2 lookahead off. It measures generation of five inputs, rendering and meter reads. Each block is 480 frames or 10 ms. Five rounds rotate six modes, 180 blocks per mode per round. Values below are medians of round percentiles and the single slowest block, in microseconds.

| Wet returns | P50 | P95 | P99 | Slowest |
| --- | ---: | ---: | ---: | ---: |
| Both off | 49.6 | 86.4 | 122.1 | 268.1 |
| Room post | 57.1 | 73.1 | 114.1 | 345.6 |
| Room pre | 60.7 | 71.4 | 115.2 | 224.2 |
| Echo post | 59.1 | 101.9 | 117.7 | 367.1 |
| Echo pre | 57.0 | 71.8 | 104.8 | 313.6 |
| Both post | 71.6 | 86.6 | 108.9 | 208.2 |

All 5,400 blocks completed within 10 ms. Each return controller occupies 4,064 bytes including one stereo block, up 48 bytes from the original room, with a 4 KiB compile-time limit. The comparison worker reserves two optional states on its stack. An echo uses one private rack, four nodes and two existing histories. Enabling reverb with pre-delay alongside it consumes four histories in total within the eight-slot cap. The live mixer has no extra fields. No persistent threads, per-block allocations, queues or timers were added.

With echo off, a local same-process comparison against `d7ba966` matched 480,000 stereo frames per mode for bypass, full-band ducking, 500 Hz dynamic EQ and EQ with room. All 1,920,000 frames matched byte for byte across four outputs, including compression and delay on and off, mute and reopen.

The following 5×4 timings compare baseline → current in microseconds. Same-process alternation used 40 rounds per state with 25 warmup and 150 timed blocks. Separate [programme benchmarks](../tests/desktop/programme_bench.cpp) ran old, new, new, old with ten rounds per version and state, 50 warmup and 500 timed blocks. Both methods met all deadlines. Separate builds returned checksum `2903791419`.

| Method | A2 meter | P50 | P99 |
| --- | --- | ---: | ---: |
| Same process | Off | 46.55 → 46.50 | 102.55 → 108.25 |
| Same process | On | 61.10 → 61.90 | 136.70 → 140.70 |
| Separate builds | Off | 48.00 → 47.35 | 120.85 → 112.90 |
| Separate builds | On | 63.40 → 61.00 | 139.55 → 134.45 |

P99 moved in both directions on the shared host, with an aggregate increase of up to 5.70 µs in the same process. These short runs cannot establish a sustained speedup.

Real audio, device latency, gaming and meeting contention, endurance and listening preference remain unverified. No user files or live devices are involved.

## Reproduce offline

Run at the repository root with a provisioned compiler and local browser test dependencies. See [hidden desktop checks](verification.md#desktop-checks).

```powershell
node --test --test-concurrency=1 tests/listeners.test.mjs
node tests/desktop/browser.mjs --audition-only
cmake -S apps/native -B .private/echo-build -A x64
cmake --build .private/echo-build --config Release --parallel 1 --target fw_echo_tests fw_ambience_tests fw_ducking_tests fw_audition_tests fw_programme_bench
ctest --test-dir .private/echo-build -C Release --parallel 1 -R '^(echo|ambience|ducking|audition)$' --output-on-failure
& ./.private/echo-build/Release/fw_echo_tests.exe
& ./.private/echo-build/Release/fw_ambience_tests.exe --bench
& ./.private/echo-build/Release/fw_programme_bench.exe
```
