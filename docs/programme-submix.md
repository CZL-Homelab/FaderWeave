# Programme submix and true-peak protection in Interview

[简体中文](programme-submix.zh-CN.md) · [Compare A/B](audition.md) · [A2 meter](programme-meter.md) · [Sound and routing](sound-and-routing.md)

With the desktop mixer stopped, choose **Interview → Submix · Compare A/B → B trial → Independent submix**. Set the host to Independent at −12 dB and the phone guest to Offset at +3 dB. Enable lookahead protection and select **Lock & match**. Check B's peak estimates and maximum reduction below the cards before comparing the matched levels.

**This is a silent, in-memory render of a three-second synthetic clip.** The default listener is A2. A keeps the rehearsal's A2 mix. B copies its input processing, sends, channel mode and bus effects. Switching selects a comparison buffer and leaves the original plan intact. Phone, scene, macro and recording permissions are unchanged.

Change **Listener** to keep separate drafts for [the local monitor and both guests](listener-submix.md). The lookahead protection below is available on A2 only.

| Mode | How B responds to the main input fader |
| --- | --- |
| Follow | Use the main value. All inputs start here. |
| Offset | Add −24 to +12 dB to the main value, clamping the result to −60 through +12 dB. |
| Independent | Keep a separate input level from −60 to +12 dB. Send gain, pan and bus gain still apply. |

A mute, Solo exclusion, disconnected send, closed bus or a main or independent fader at −60 dB keeps that path closed. Native code rescales only the effective A2 coefficients. Zero stays zero. Edits invalidate the result and require a new match. Reset restores Follow and turns protection off. Closing discards the draft.

## Two stages of protection

- The [mixer](../apps/native/audio/mixer.cpp) still limits individual samples to −1 dBFS. The reconstructed signal can peak higher between samples.
- [Lookahead protection](../apps/native/audio/true_peak.cpp) defaults to bypass and processes only B's post-limiter copy. Both channels use one gain. Detection uses the meter's 4× estimate and an internal target of −1.30 dBTP to allow for gain changes. Nine groups of 32 frames hold recent peaks. Gain falls by at most 1/192 and rises by at most 1/4800 per frame. Hard mute, enable changes and reset clear the delay, filter history and control state.
- Enabling protection adds 240 frames at 48 kHz, or 5 ms including detection. Bypass adds zero frames. The renderer drains the delay with zeros and crops the equal-length prefix before matching. The original A2, monitor, call and recording tap bypass this delay. B excludes external output synchronization.
- B is remeasured before matching. A peak estimate above −1 dBTP rejects the result before a matching trim could mask it. Matching then verifies the adjusted samples separately. Frequency and boundary errors limit the estimate. Other reconstruction filters, encoders or hardware may produce different peaks.
- The [comparator](../apps/native/audio/audition.cpp) uses the existing single cancellable job. There are no extra threads or timers. Limiter state occupies 2,512 bytes, with one 512-byte read-only coefficient table shared across detectors. The meter occupies 129,008 bytes. B reserves up to 240 additional stereo frames, or 1,920 bytes. Process and allocator overhead are excluded.

## Synthetic checks

Windows x64, MSVC Release, 2026-12-29. All peak estimates in this table precede the loudness matching trim.

| Input | Before, dBTP | After, dBTP |
| --- | ---: | ---: |
| 12 kHz, amplitude 1.1, initial phase π/4, 10 ms fades at both ends | +0.8287 | −1.3000 |
| Injected 1.1 impulse and a final pair of 0.88 samples | +0.9534 | −1.3000 |
| Dense alternating peaks | +6.3665 | −1.2974 |
| Connected Interview programme sources raised independently to +12 dB | −0.9843 | −1.3000 |

The 12 kHz sample peak was −2.1824 dBFS. FFmpeg 7.1.1 ebur128 independently reported +0.8 and −1.3 dBTP. GCC 14.2 scalar and SIMD builds produced byte-identical samples for half-second raw, protected and dense-peak fixtures. Audio stayed in memory pipes. FFmpeg is only a local reference.

[Native tests](../tests/desktop/true_peak_tests.cpp) cover 1, 37, 480, 511 and 2048-frame chunks, mute clearing, enable transitions, reset, recovery and impulse alignment. Bypass preserves samples exactly. Quiet protected material matches the bypass after delay compensation. [Bridge checks](../tests/desktop/audition_tests.cpp) selected a preset, Dry and a protected submix. Each time all four outputs including the recording tap were rerendered against the original. Three checks of 4 × 75 × 480 frames produced 432,000 byte-identical stereo frames. No recording file was created.

## Short-run costs

With comparison closed, the [five-input, four-output benchmark](../tests/desktop/programme_bench.cpp) ran against `5fe938b` in old, new, new, old order. Each mode had ten rounds, with 50 warm-up and 500 timed blocks per round. Figures are medians of round percentiles in microseconds per 480-frame block.

| Continuous meter | Build | P50 | P95 | P99 |
| --- | --- | ---: | ---: | ---: |
| Off | Baseline | 36.70 | 45.05 | 60.80 |
| Off | Current | 37.45 | 47.35 | 60.00 |
| On | Baseline | 89.50 | 113.85 | 144.65 |
| On | Current | 51.15 | 63.30 | 81.45 |

The three fractional phases run in parallel, preserving accumulation order within each phase. Meter-on P50 fell 42.8%. Meter-off P50 rose 0.75 µs. A2 checksums agreed and no resync occurred. An earlier scalar trial had three blocks over 10 ms, two with the meter off, with a maximum of 37.76 ms. No such blocks occurred in the final paired runs above. Short tests cannot establish the cause of the earlier stalls or rule out future dropouts.

- Five alternating pairs of complete three-second submix comparisons took a median of 47.36 ms in bypass and 52.91 ms with protection. The limiter alone had a P50 of 24.2 µs/block.
- The existing three-path Program preset comparison took a median of 150.99 ms before and 76.67 ms after, five trials each. These measurements exclude UI, worker dispatch and devices. Computation time and the signal delay of 5 ms are separate.

Prepare a Release build and Node 24 dependencies using the [desktop verification guide](verification.md#desktop-checks). Listening, receiving endpoints, hardware round trips, endurance and full standards compliance remain unverified.

```powershell
cmake --build .private/windows-x64 --config Release --target fw_true_peak_tests fw_audition_tests fw_programme_tests fw_programme_bench
.\.private\windows-x64\Release\fw_true_peak_tests.exe
.\.private\windows-x64\Release\fw_true_peak_tests.exe --bench
.\.private\windows-x64\Release\fw_audition_tests.exe
.\.private\windows-x64\Release\fw_audition_tests.exe --bench
.\.private\windows-x64\Release\fw_programme_tests.exe
.\.private\windows-x64\Release\fw_programme_bench.exe
node tests/desktop/browser.mjs --audition-only
```
