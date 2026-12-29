# Short convolution and early reflections

[简体中文](voice-ir.zh-CN.md) · [Shared voice reverb](voice-room.md) · [Two-tap echo](voice-echo.md) · [Sound and routing](sound-and-routing.md)

With the mixer stopped, open **Interview → Submix · Compare A/B → B trial → Independent submix**. Pick a listener, enable **Short IR · Early reflections**, adjust the voice sends and choose **Lock & match**. The readout lists the included voices, reflection count, response length, wet sample peak before the bus and matched results. For a comparison with algorithmic reverb, keep the faders fixed and lock once for each effect separately. Each lock matches loudness independently. You can also run the effects in parallel.

**Off by default. These voice sends affect only the selected listener’s synthetic B copy.** The silent preview measures three seconds after 500 ms of warmup. Only results and an envelope leave the renderer. Dry and A stay unchanged before matching. Matching can change all three trims. Closing the comparison clears all listener drafts. This comparison has no file picker, live playback, scene, recorder, macro or phone integration.

For a running mix, add [Short convolution](node-studio.md#live-echo-and-short-convolution) to a send or bus. It starts at 18% wet and uses a single existing history slot. Both versions share the [fixed response](../apps/native/audio/early_reflections.hpp). They accept no external files. The [parity test](../tests/desktop/short_ir_tests.cpp) feeds 15,017 stereo frames in different block sizes at 100% wet. Every sample agrees within 0.000001.

The integrated Windows x64 preview uses a 4,008-byte controller per return. Only the enabled short IR preview needs the separate 37,896-byte processor. The controller, processor and 1,280-byte response together occupy 43,184 bytes within the 48 KiB budget.

## Response and safeguards

- The [convolver](../apps/native/audio/short_ir.cpp) uses a fixed synthetic stereo impulse response. At 48 kHz each nonzero frame has four coefficients mapping two inputs to two outputs. Supported lengths are 2 to 4,096 frames with 1 to 64 reflections. The built-in response uses both limits, spanning 85.33 ms. Direct sparse convolution takes at most 30,720 stereo matrix accumulations per block of 1 to 480 frames. No feedback or block buffering delay.
- Delays must be strictly increasing, positive and within the response. Each reflection must have a nonzero coefficient. For each output the sum of absolute coefficients across both inputs and all times cannot exceed one. Loading clears old state before validation and copies valid coefficients. Empty, oversized, nonfinite or out-of-range data fails closed. Invalid processing blocks, lost controllers or inconsistent routes clear the output block, invalidate the response and reject the comparison. Recovery requires a fresh preparation. The view can specify only three send levels and tap position. Extra paths, coefficients or length parameters are refused.
- [Voice sends](../apps/native/audio/ambience.cpp) start at −15 dB and range from −60 dB (off) to 0 dB. Post-fader follows B and send inserts. Pre-fader retains the effective A level and requires a send without inserts. Mute, solo and disconnection take priority. A closure, even with reopening in one block, or a discontinuity clears the shared tail. This can shorten other voices on that return.
- Phone and tablet previews exclude self and unverified OBS audio first. Neither OBS nor the player feeds voice sends. Unknown bus links block the preview. Convolution, reverb and echo have separate sends and histories. Wet signals join one dry contribution before bus processing and sample limiting. They never drive ducking. Added direct-path latency is zero. Optional A2 true-peak protection adds 240 frames with separate compensation.

## Integration with output timing and device swaps

The integration on `028518f` keeps all three returns private to Interview B. The normal renderer compiles out preview processing. The preview visits only enabled returns. Within a synthetic mixer, send inserts run before output alignment. The dry signal, ducking detector and wet sends share the aligned samples. Returns join the dry signal before bus effects and limiting. The desktop comparison separately strips session-owned alignment banks before rendering Dry, A or B. It cannot read, fill or rewind a live output ring.

- [Ordering and reset tests](../tests/desktop/ambience_tests.cpp) swapped the send channels and inverted the bus. A 553-frame offset reproduced all 15,360 stereo frames of the independent reference with that exact shift, including both echo taps, early reflections and room. A missing bank or changed offset rejects the wet pass. The tests cover mute, close/reopen within one update, discontinuity, input and output replacement and capture underrun for three returns at both fader positions.
- [Bridge tests](../tests/desktop/audition_tests.cpp) set output offsets of 0, 17, 25 and 250 ms. Three additional selections with dynamic EQ and all returns enabled preserved 432,000 stereo frames across the four post-limiter recording taps. Changing the offset invalidated the result. [Isolation tests](../tests/desktop/ducking_tests.cpp) verified that an injected bank remained unchanged and that the private preview matched its unaligned counterpart byte for byte. [Scene checks](../tests/listeners.test.mjs) keep these controls out of v1 scenes.

### Integration measurements before sharing the echo instruction

Windows x64 MSVC Release, 2026-12-30. Two short serial runs in opposite orders, ten rounds per configuration. Figures are median round P50 / P99 in microseconds per 480-frame block at 48 kHz. The synthetic 5×4 benchmark times the ordinary mix path. Each B measurement includes dynamic EQ and one listener.

| Path | `028518f` | Integrated |
| --- | ---: | ---: |
| 5×4, meter off | 42.05 / 86.85 | 42.70 / 84.20 |
| 5×4, meter on | 54.40 / 112.40 | 56.05 / 118.60 |
| B, all returns off | 49.60 / 71.00 | 45.40 / 98.05 |
| B, room post | 60.35 / 90.95 | 56.30 / 122.45 |
| B, echo post | — | 57.55 / 110.05 |
| B, short IR post | — | 70.80 / 163.95 |
| B, all three post | — | 94.35 / 165.15 |

The ordinary mixer occupied 3,674,968 bytes in both builds. Its A2 checksum stayed `2903791419`. One return controller used 4,072 bytes. The highest round P99 with all three returns was 444.5 µs. No timed block crossed 10 ms. The two orders moved P99 in opposite directions for the meter-on and wet-off cases. These data cover offline calls only. They do not establish a speedup, hardware swap latency or sustained performance.

## Original synthetic trial at `5df7414`

Windows x64, MSVC Release, 2026-12-29. Tests ran serially at low priority.

- [Impulse and reference checks](../tests/desktop/short_ir_tests.cpp) reconstructed the four paths sample by sample with unit impulses on each side. Left reached left/right at frames 1,423/1,867. Right reached right/left at 1,601/2,111. Times exclude the existing 960-frame FIFO. Across 15,017 frames with varying block sizes, maximum absolute errors against double precision and linear superposition were 1.789×10⁻⁷ and 1.714×10⁻⁷. The limit was 10⁻⁶.
- With a unit left impulse, route gain 0.5, 0 dB send, room pre-delay 0 ms and decay 50, both returns had the same first arrivals. In a one-second window, the last IR sample at or above −80 dBFS was at frame 4,095 with exact silence thereafter. Reverb reached frame 15,896 and retained 2.966% of wet energy from frame 4,096 onward. The three parallel returns matched the three individual renders minus two dry copies to about 2×10⁻⁹. A 12 dB cut on B separated pre and post wet peaks by 12 dB.
- [Guest tests](../tests/desktop/ducking_tests.cpp) varied one guest while programme and peer changed. Each guest alone could drive programme limiting. With convolution enabled, 475,200 stereo frames of self monitors including tails matched byte for byte across bypass, full-band ducking and 500 Hz dynamic EQ. Varying only OBS with dynamic EQ left 158,400 guest frames identical.
- With [all three returns](../tests/desktop/ambience_tests.cpp), forcing self and OBS sends open left 864,000 stereo frames identical across Dry, A and B. A2 with dynamic EQ and true-peak protection matched at −4.016 dBTP. Five [bridge selections](../tests/desktop/audition_tests.cpp) preserved 720,000 stereo frames byte for byte at four post-limiter recording taps. No recording started.

### Original trial cost and limits

The [single-listener B benchmark](../tests/desktop/ambience_tests.cpp) includes generation of five inputs, 500 Hz dynamic EQ, rendering and meter reads with lookahead off. Each block is 480 frames or 10 ms. Five rounds rotate nine modes, 180 blocks per mode per round. Key post-fader combinations are shown in microseconds. P50, P95 and P99 are medians of round percentiles.

| Wet returns | P50 | P95 | P99 | Worst round P99 | Slowest block |
| --- | ---: | ---: | ---: | ---: | ---: |
| Off | 42.1 | 81.8 | 100.5 | 136.6 | 253.0 |
| Reverb | 51.0 | 94.0 | 116.3 | 212.6 | 308.4 |
| Reverb and echo | 61.9 | 78.5 | 141.2 | 405.2 | 636.7 |
| Short IR | 71.5 | 123.6 | 144.8 | 376.5 | 551.1 |
| Reverb and short IR | 79.6 | 185.7 | 313.1 | 870.1 | 1,410.2 |
| All three | 89.0 | 168.1 | 239.2 | 734.0 | 873.0 |

All 8,100 blocks finished within 10 ms. Every round P99 met the 1 ms trial budget. Individual blocks could take longer, including 1.4102 ms with reverb and short IR.

Each return controller occupies 4,072 bytes, up one 8-byte pointer. The comparison worker reserves three optional controller slots on its stack. Only an enabled IR allocates the 37,896-byte processor with a 4,576-frame history and a coefficient copy. One controller, the processor and the 1,280-byte fixed response total 43,248 bytes under a 48 KiB compile-time limit. No delay slots are needed. The live mixer remains 3,674,232 bytes. No new persistent worker, queue or per-block heap allocation.

The two memory flags run one full comparison each, with room, echo, dynamic EQ and A2 protection. In three alternating process pairs, polling Windows `PeakWorkingSet64` every 8 ms gave 10,844 KiB off and 10,884 KiB on for the final test binary. An earlier build of the test measured 10,848–10,852 KiB off and 10,892 KiB on. These are observed process peaks. Their difference includes allocator and page effects.

### Convolution off, compared with `1a48b6b`

A local same-process harness built both mixer revisions in separate namespaces. Bypass, full-band ducking, dynamic EQ, EQ with room and EQ with both room and echo each matched 480,000 stereo frames across four outputs. The 2,400,000 frames matched byte for byte with bus compression and delay switched on and off, including a mute and reopen.

For the 5×4 programme path, the same-process harness alternated revisions for 40 rounds per state, with 25 warmup and 150 timed blocks. Separate [programme benchmarks](../tests/desktop/programme_bench.cpp) ran in both orders, old–new–new–old and new–old–old–new, for 20 rounds per revision and state with 50 warmup and 500 timed blocks. All met the 10 ms deadline. All separate runs returned checksum `2903791419`. Figures are baseline → candidate, in microseconds.

| Method | A2 meter | Median P50 | Median P99 |
| --- | --- | ---: | ---: |
| Same process | Off | 41.85 → 41.70 | 73.05 → 70.75 |
| Same process | On | 54.80 → 54.15 | 120.70 → 93.65 |
| Separate builds | Off | 41.80 → 40.50 | 98.55 → 91.60 |
| Separate builds | On | 55.50 → 52.55 | 118.00 → 128.35 |

With metering on, the two separate orders gave P99 of 98.00 → 108.50 and 140.50 → 145.45 µs. The pooled P99 rose by 10.35 µs while the same-process figure fell. These short runs on a shared host cannot establish a sustained speed change.

This trial covers one fixed sparse response. Longer dense convolution, authorized room files, real audio, listening preference, hardware latency, gaming load and endurance remain unverified.

## Reproduce offline

Run at the repository root with local prerequisites already provisioned. See also [hidden desktop tests](verification.md#desktop-checks).

```powershell
node --test --test-concurrency=1 tests/listeners.test.mjs tests/studio.test.mjs
node tests/desktop/browser.mjs --audition-only
cmake -S apps/native -B .private/ir-build -A x64
cmake --build .private/ir-build --config Release --parallel 1 --target fw_short_ir_tests fw_echo_tests fw_ambience_tests fw_ducking_tests fw_audition_tests fw_programme_bench fw_mixer_tests fw_swap_tests
ctest --test-dir .private/ir-build -C Release --parallel 1 -R '^(short_ir|echo|ambience|ducking|audition|mixer|device_swap)$' --output-on-failure
& ./.private/ir-build/Release/fw_short_ir_tests.exe
& ./.private/ir-build/Release/fw_short_ir_tests.exe --memory-off
& ./.private/ir-build/Release/fw_short_ir_tests.exe --memory-on
& ./.private/ir-build/Release/fw_ambience_tests.exe --bench
& ./.private/ir-build/Release/fw_programme_bench.exe
```
