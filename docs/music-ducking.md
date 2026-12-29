# Duck music under speech

[简体中文](music-ducking.zh-CN.md) · [Listener submixes](listener-submix.md) · [Programme protection](programme-submix.md) · [Roadmap](sound-and-routing.md)

With the mixer stopped, choose **Interview → Submix · Compare A/B → B trial → Independent submix**. Pick **Phone monitor**, enable **Duck music under speech** and select **Lock & match**. Below the cards, check the voice sends used and the maximum cut applied to the player. Switch to the tablet to try a different setting for that guest. Reset clears the current draft. Closing the comparison clears all drafts.

**Off by default, this affects only the selected listener's synthetic B copy.** Interview silently analyzes a fixed three-second clip. Dry and A skip ducking. All three versions still participate in loudness matching. Original outputs, recording, scenes, phone controls and macros never receive this setting. The preview cannot establish remote reception, listening quality or acoustic echo removal.

| Listener | Eligible triggers | Excluded from detection |
| --- | --- | --- |
| A1 local monitor and A2 programme | Host, phone, tablet | OBS return and player |
| A3 phone monitor | Host, tablet | Phone, OBS return and player |
| A4 tablet monitor | Host, phone | Tablet, OBS return and player |

Mute, solo, closed sends and B faders may further narrow the list. The native renderer derives triggers from the effective matrix. The UI sends only an on/off flag. Unverified routes, a supplied trigger mask, a missing player or no eligible voice block the preview. A connected voice can stay below threshold and produce zero cut. Old results cannot stand in for a new measurement.

The following notes cover full-band mode. To compare selective processing, enable Duck music under speech, choose [Dynamic EQ · 500 Hz](dynamic-eq.md) in the range selector and lock the comparison again.

## Signal order

1. The [comparator](../apps/native/audio/audition.cpp) removes the guest and unverified OBS return from that guest's feed before creating private mixers and histories for each version. B verifies trigger and target sends before allocating samples. Each pass renders only the selected destination.
2. The [processor](../apps/native/audio/interview.hpp) takes the maximum absolute stereo peak across eligible voices per frame, after faders, pan and send effects. Only gain travels from the detector to the player. Each voice still enters the original sum once. Stereo-linked attenuation applies only to input five after its send effects, before the selected bus effects and sample limiter.
3. The fixed broadband compressor uses a −36 dBFS threshold, a ratio of two to one and a maximum cut of 12 dB. Attack and release are one-pole time constants of 10 and 180 ms. Muted sends stop feeding the detector and the remaining gain recovers smoothly. Editing the mix invalidates the preview. Rematching starts with fresh state. The maximum cut excludes the 500 ms warmup.
4. Ducking adds no lookahead delay. The separate A2 true-peak option still adds 240 frames. The controller handles at most 480 frames per block. Its size went from 1,960 bytes in d8eb8b2 to 2,224 bytes with optional dynamic EQ. It adds no persistent worker, timer or queue. The normal [Mixer](../apps/native/audio/mixer.cpp) path compiles without detector processing. Arbitrary sidechain wiring, bus-return keys and live device processing remain out of scope.

## Synthetic checks

2026-12-29, Windows x64, MSVC Release, 48 kHz. All inputs were generated in memory.

- The [nonlinear isolation test](../tests/desktop/ducking_tests.cpp) keeps the host, peer and player fixed, drives each guest in turn and rotates the order of the three output pulls. Each guest alone triggered the programme sample limiter. With lookahead enabled they also triggered 0.315 and 1.392 dB of true-peak reduction respectively. The programme's maximum music cut exceeded 11.98 dB for both guests.
- The programme and peer changed during the burst and the tails. Each guest's own monitor remained audible and byte-identical across 316,800 stereo frames including release, with ducking both off and on. Forcing open loud self and OBS sends also matched manually disconnected reference previews across 864,000 frames covering Dry, A and B.
- With a left-only trigger and right-only player, gain reached 0.526661 after 10 ms. Driving the muted input hard kept the left channel at zero. The right recovered monotonically to 0.724528 after 180 ms and 0.999962 at the end.
- [Bridge tests](../tests/desktop/audition_tests.cpp) cover cancellation, stale selections, unauthorized fields, a missing player and recovery. Selecting ducked B for all four listeners left 576,000 stereo frames at the four recording taps byte-identical. No recording started. A separate local comparison linked `9f22737` and the new mixer in one process. Across all four original outputs, 480,000 frames were byte-identical with and without compression and delay, including mute and reopen.

### Resources and timing

| P50 / P95 / P99 (µs) | 9f22737 | Current |
| --- | ---: | ---: |
| A2 meter off | 38.85 / 48.15 / 74.20 | 38.50 / 46.90 / 86.55 |
| A2 meter on | 49.90 / 62.05 / 86.90 | 50.25 / 61.70 / 84.00 |

These are timings for 10 ms blocks on the original mix. Ran `fw_programme_bench` in old, new, new, old order. Each version and meter state had ten rounds of 50 warmup and 500 timed blocks. Values are medians of round percentiles. All 20,000 blocks finished within the deadline with output checksum `2903791419`. With metering off, P99 increased by 12.35 µs. A separate alternating, same-process comparison saw P99 move from 59.30 to 59.15 µs with metering off and from 80.70 to 97.75 µs with metering on. Tail timings varied in both directions.

The separate `fw_ducking_tests --bench` rotates ducking off and on across three outputs with two compressor and delay chains. It includes generation and meter reads, with optional true-peak protection off. Five rounds per state, 165 blocks per round. P50 / P95 / P99 were 55.7 / 71.6 / 80.6 µs off and 66.7 / 88.4 / 154.9 µs on. The slowest of 1,650 blocks took 372.9 µs. The actual preview computes only one destination. These short synthetic runs on a shared host do not measure system CPU, device latency, listening quality or endurance.

## Reproduce

Run from the repository root. See also [device-free desktop checks](verification.md#desktop-checks).

```powershell
node --test tests/listeners.test.mjs tests/control.test.mjs
node tests/desktop/browser.mjs --audition-only
cmake -S apps/native -B .private/ducking-build -A x64
cmake --build .private/ducking-build --config Release --parallel 1 --target fw_ducking_tests fw_audition_tests fw_listener_tests fw_programme_bench
ctest --test-dir .private/ducking-build -C Release -R 'ducking|audition|listener' --output-on-failure
& ./.private/ducking-build/Release/fw_ducking_tests.exe --bench
& ./.private/ducking-build/Release/fw_programme_bench.exe
```
