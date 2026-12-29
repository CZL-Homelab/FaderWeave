# Shared voice reverb preview

[简体中文](voice-room.zh-CN.md) · [Listener submixes](listener-submix.md) · [Dynamic EQ](dynamic-eq.md) · [Roadmap](sound-and-routing.md)

With the mixer stopped, choose **Interview → Submix · Compare A/B → B trial → Independent submix**. Pick a listener, enable **Shared voice reverb**, adjust the sends and select **Lock & match**. The result lists the voices used and the wet sample peak before the bus. Edits require a new comparison. Switching listeners retains their individual drafts. Reset affects the current listener. Closing the comparison clears all drafts.

**Off by default. Only the selected listener’s three-second synthetic B copy receives the return.** The preview runs silently in memory. Dry and A keep their original samples before matching. Matching trims can change on all three sides. The original mix, devices, recorder taps, scenes, shortcuts and phone controls never receive room settings.

## Signal path

| Listener | Eligible reverb sends |
| --- | --- |
| A1 local monitor and A2 programme | Host, phone, tablet |
| A3 phone monitor | Host, tablet |
| A4 tablet monitor | Host, phone |

- Eligible voices share one [room](../apps/native/audio/ambience.cpp) within each listener’s copy. Independent sends start at −15 dB and range from −60 to 0 dB. The lowest setting turns a send off. Each listener gets a new render from permitted voices. No programme tail is reused. The OBS return and player cannot enter any room. All three sides of a guest preview exclude the guest and unverified OBS return upstream.
- **Post B fader** follows the listener’s B level and send insert. **Pre B fader** retains the effective A send level, undoing only B’s linear adjustment and preserving pan, input processing and the opening ramp. A selected voice with a send insert blocks pre-fader mode. Mute, Solo, disconnected paths and either fader at −60 dB close both modes.
- Each voice is read once. The ducking and dynamic EQ detectors tap the original triggers. The room cannot drive them. Independent sends feed a zero-feedback, wet-only delay and a four-tap, wet-only reverb. The return joins the original sum once before bus effects and the −1 dBFS sample limiter. The wet peak in dBFS is measured after 500 ms of warmup, before bus processing and loudness matching. A silent return is labelled. Optional A2 true-peak protection still compensates 240 frames.
- Pre-delay ranges from 0 to 100 ms. Zero omits the delay node. Decay adjusts feedback from 0.25 to 0.802 over a 0–80% control range with damping fixed at 55%. This parameter has no direct conversion to room RT60. Intentional pre-delay and reflections remain in the comparison. Added direct-path latency is zero frames.
- A shared tail cannot be separated retrospectively. Muting a contributor, a discontinuity or closing and reopening within one block clears that listener’s whole room history. Other voices can lose their tails too. Normal edits invalidate the previous comparison. Missing eligible sends, a mismatched listener, unverified returns, exhausted effect slots and unsupported pre-fader paths block the preview. There is no fallback route.

## Synthetic measurements

Windows x64, MSVC Release, 2026-12-29, stereo at 48 kHz. The [impulse test](../tests/desktop/ambience_tests.cpp) injects unit impulses on each axis separately after warmup. Times exclude the existing 960-frame FIFO. Pre-delay is 20 ms or 960 frames.

| Input | First same-side reflection | First opposite-side reflection |
| --- | --- | --- |
| Left | Left at 2,383 frames, 49.65 ms | Right at 2,827 frames, 58.90 ms |
| Right | Right at 2,561 frames, 53.35 ms | Left at 3,071 frames, 63.98 ms |

The return added no extra dry impulse. A 0 dB send produced a wet peak of 0.5. Lowering B to −12 dB retained 0.5 pre-fader and gave 0.1255943 post-fader. The 24 dB difference between two independent sends was accurate to within 0.0001 dB. Tests also covered 0 and 100 ms pre-delay.

The table gives the last frame reaching −80 dBFS on either channel within one second, and total stereo energy at 200–500 ms relative to 0–200 ms. Left and right refer to separate injections. Times start at the direct impulse and include 20 ms pre-delay.

| Decay | Last threshold crossing, L / R input, frames | Relative late energy, L / R |
| ---: | ---: | ---: |
| 0% | 9,454 / 10,142 | −61.79 / −60.02 dB |
| 50% | 18,460 / 19,328 | −28.99 / −28.03 dB |
| 80% | 38,072 / 38,826 | −15.88 / −15.51 dB |

[Nonlinear checks](../tests/desktop/ducking_tests.cpp) rotate three output pulls and vary each guest in turn. Programme and peer changed during both the burst and tail. Each guest alone drove the programme limiter. Both room states covered bypass, full-band ducking and 500 Hz dynamic EQ. Each guest’s own monitor stayed byte-identical across 950,400 stereo frames in total, including 475,200 with the room enabled. Varying only OBS left both guest returns identical over 158,400 frames. Forcing open self and OBS sends in the comparison checked another 864,000 frames across Dry, A and B.

[Bridge checks](../tests/desktop/audition_tests.cpp) compared all four original recorder taps byte for byte over 720,000 stereo frames during five selections with reverb enabled. Only synthetic buffers were inspected. No recording started. Checks also cover malformed requests, cancellation, stale replies, reset and recovery.

## Cost and limits

These measurements apply to `d7ba966`. See [two-tap echo](voice-echo.md) for the six-state benchmark and [short convolution](voice-ir.md) for the integrated storage limits.

The [benchmark](../tests/desktop/ambience_tests.cpp) keeps 500 Hz dynamic EQ on and A2 lookahead off. It measures five synthetic inputs, one stereo B output and meter reads. Each of five rounds rotates three states, 180 blocks per state, 480 frames or 10 ms per block. The table shows medians of round percentiles and the single slowest block, in microseconds.

| Room | P50 | P95 | P99 | Slowest |
| --- | ---: | ---: | ---: | ---: |
| Bypassed | 42.5 | 53.1 | 62.1 | 120.2 |
| Post B fader | 52.1 | 67.8 | 86.5 | 160.0 |
| Pre B fader | 51.8 | 67.8 | 82.9 | 312.7 |

All 2,700 blocks took under 10 ms. Each state retained its own checksum. The controller occupies 4,016 bytes including one stereo block, below the 4 KiB compile-time limit. Optional storage lives on the comparison worker’s stack. No new state is stored in the live mixer. The private plan reserves one rack, consuming one existing history slot for reverb and one more with pre-delay, within the eight-slot limit. No new persistent threads, queues, timers or per-block allocations.

A local same-process comparison against `d7fab83` alternated compression and delay on and off, including mute and reopen. With reverb off, all four outputs matched byte for byte over 480,000 stereo frames per mode for bypass, broadband ducking and 500 Hz EQ, 1,440,000 in total. The measured B copy combining room, EQ and A2 protection reached −3.52 dBTP after matching, with 240 frames compensated.

The original 5×4 mix was also timed with the new room off. Values below are medians of per-round percentiles in µs, baseline → current. The local paired harness alternated versions in one process over 40 rounds per state, including the initial ten and three repeat batches. Each used 25 warmup and 150 timed blocks. The separate [programme benchmark](../tests/desktop/programme_bench.cpp) ran old, new, new, old with 10 rounds per version and meter state, each with 50 warmup and 500 timed blocks.

| Comparison | A2 metering | P50 | P99 |
| --- | --- | ---: | ---: |
| Same process | Off | 39.90 → 39.15 | 65.30 → 62.55 |
| Same process | On | 52.50 → 52.80 | 90.80 → 99.95 |
| Separate builds | Off | 36.50 → 38.45 | 62.75 → 78.15 |
| Separate builds | On | 47.95 → 50.50 | 73.10 → 83.20 |

No block reached 10 ms. The separate builds returned the same checksum `2903791419`. P99 increased by up to 15.40 µs in these aggregate results. Tail timings varied between runs on the shared host. The data do not establish a speedup or a stable estimate of background overhead.

Real speech, gaming and meeting contention, hardware latency, whole-system power, endurance and listening quality remain unverified. Shared returns remain private to the comparison. [Live inserts](node-studio.md#live-echo-and-short-convolution) can apply individual effects to a send or bus.

## Reproduce

Run from the repository root. Use the [device-free checks](verification.md#desktop-checks) for the hidden desktop host.

```powershell
node --test tests/listeners.test.mjs
node tests/desktop/browser.mjs --audition-only
cmake -S apps/native -B .private/room-build -A x64
cmake --build .private/room-build --config Release --parallel 1 --target fw_ambience_tests fw_ducking_tests fw_audition_tests fw_dynamic_eq_tests fw_listener_tests fw_programme_bench
ctest --test-dir .private/room-build -C Release -R 'ambience|ducking|audition|dynamic_eq|listener' --output-on-failure
& ./.private/room-build/Release/fw_ambience_tests.exe
& ./.private/room-build/Release/fw_ambience_tests.exe --bench
& ./.private/room-build/Release/fw_programme_bench.exe
```
