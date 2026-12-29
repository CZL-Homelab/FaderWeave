# 500 Hz dynamic EQ preview

[简体中文](dynamic-eq.zh-CN.md) · [Full-band ducking](music-ducking.md) · [Listener submixes](listener-submix.md) · [Roadmap](sound-and-routing.md)

With the mixer stopped, choose **Interview → Submix · Compare A/B → B trial → Independent submix**. Select a listener, enable **Duck music under speech**, change the range from **Full band** to **Dynamic EQ · 500 Hz**, then choose **Lock & match**. Switching listeners preserves their drafts. Reset turns ducking off and restores Full band as the initial choice.

**Off by default. Only B in the silent three-second synthetic comparison is processed.** The result reports the maximum centre cut commanded by the detector, excluding warmup. Actual levels also depend on the player's spectrum, bus effects and loudness matching. Changing the range invalidates the result. No playback, network audio, hardware or recording is involved.

## Signal path and limits

- The built-in player uses a 545 Hz amplitude-modulated tone. The fixed 500 Hz band provides a repeatable overlap test. Automatic selection of competing frequencies is outside this experiment.
- The [filter](../apps/native/audio/voice_band.hpp) uses a second-order bandpass with unity gain at the centre and Q of 1 at 48 kHz. Each eligible voice gets its own two cascaded detector sections. The largest absolute value across channels and sources drives a linked stereo gain. One bandpass per player channel gives `dry + (gain − 1) × bandpass`. The poles stay fixed. There are no extra lookahead frames. Level and phase change around the band.
- The [controller](../apps/native/audio/interview.hpp) retains the −36 dBFS threshold, two-to-one ratio, 12 dB maximum cut and 10 ms attack and 180 ms release time constants. Full recovery takes several time constants. Muting clears that key's filter state and releases the remaining gain smoothly. Closing the player clears its filter state. A listener switch or a new comparison creates independent history.
- Phone and tablet each exclude self and the OBS return. No listener can use OBS as a detector source. Only the existing voice-to-player relationship is allowed. Missing paths, unknown links, frequency selection while ducking is off, mismatched frequency acknowledgements and stale results cannot produce a usable preview. Optional A2 true-peak protection still incurs 240 compensated frames.

## Separated-tone checks

Windows x64, MSVC Release, 2026-12-29. The [synthetic test](../tests/desktop/dynamic_eq_tests.cpp) measures before loudness matching. All inputs and outputs stay in memory.

The player uses five coherent tones with different initial phases, each with amplitudes of 0.055 left and 0.045 right. The key is a quadrature stereo sine at 500 Hz with amplitude 0.45. After one second of warmup, the test subtracts the known normal voice send and projects 9,600 frames onto sine and cosine references. Level and phase are relative to bypass. Both channels are checked and the sample limiter must remain inactive.

| Frequency | Bypass | Full band | Dynamic EQ | EQ phase shift |
| ---: | ---: | ---: | ---: | ---: |
| 50 Hz | 0 dB | −12.00 dB | −0.041 dB | −4.31° |
| 350 Hz | 0 dB | −12.00 dB | −4.109 dB | −34.90° |
| 500 Hz | 0 dB | −12.00 dB | −12.000 dB | ≈ 0° |
| 750 Hz | 0 dB | −12.00 dB | −3.491 dB | +33.41° |
| 8 kHz | 0 dB | −12.00 dB | −0.013 dB | +2.44° |

- Both far-band probes meet the experimental bounds of less than 0.1 dB level change and 6° phase change. Moving the key to 50 Hz or 8 kHz changed all five steady-state levels by less than 0.00006 dB at the tested amplitude and window. Phase shifts around 350 and 750 Hz are substantial.
- Single-tone measurements use a left-only 500 Hz key. Each entry shows the worse channel. Harmonics include orders two through five below Nyquist, so only the second harmonic counts at 8 kHz. The remainder includes all energy outside the fundamental, including sidebands and numerical error. Values are dBc relative to each output's fundamental and are limited by the generator and floating-point precision.

| Tone | Bypass harmonics | Bypass remainder | Full harmonics | Full remainder | EQ harmonics | EQ remainder |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 50 Hz | −155.63 | −131.40 | −151.77 | −66.54 | −151.53 | −98.27 |
| 500 Hz | −145.18 | −129.38 | −67.69 | −67.55 | −67.69 | −67.55 |
| 8 kHz | −151.05 | −129.50 | −103.10 | −66.53 | −136.65 | −103.26 |

- The muted key continued receiving input and reopened onto zeros. Player gain recovered monotonically. At 10 ms resolution it first came within 0.1 dB of unity at 760 ms. Maximum absolute gain error against the expected release was below 0.000001. Reopening the muted player onto zeros produced no tail.
- The [nonlinear tests](../tests/desktop/ducking_tests.cpp) vary each guest in turn with bypass, full-band ducking and dynamic EQ. Either guest alone drove sample limiting. Optional true-peak protection added 0.315 and 1.392 dB of reduction respectively. Programme and peer changed while self-monitoring stayed byte-identical across 475,200 stereo frames including release tails. With dynamic EQ and forced-open self and OBS sends, 864,000 frames across Dry, A and B matched manually disconnected paths.
- [Bridge tests](../tests/desktop/audition_tests.cpp) selected dynamic EQ for each of four listeners. The original outputs remained byte-identical across 576,000 frames at the post-limiter recording taps. No recording was made.

## Cost and disabled-path checks

The three-output synthetic fixture rotates bypass, full-band and dynamic modes. Each mode has five rounds of 165 blocks, 480 frames per block. Timings include generation, two compressor and delay chains and meter reads. Optional true-peak protection is off. Percentiles are medians across rounds.

| Mode, µs | P50 | P95 | P99 | Slowest block |
| --- | ---: | ---: | ---: | ---: |
| Bypass | 62.6 | 78.4 | 127.9 | 285.0 |
| Full band | 75.0 | 85.0 | 160.5 | 347.0 |
| 500 Hz dynamic EQ | 87.9 | 155.8 | 212.9 | 323.9 |

The experimental budget is a median P99 below 1 ms per 10 ms block across three outputs and at most 2.5 KiB per controller. Measured size was 2,224 bytes, up 264 bytes from the original broadband controller. All 2,475 blocks took less than 10 ms. Checksums stayed stable within each mode. An actual preview computes only one listener. No persistent worker, queue, timer or per-block allocation was added.

A separate same-process comparison against `d8eb8b2` alternated compression and delay on and off, including mute and reopen. All four original outputs matched byte for byte across 480,000 stereo frames. The existing full-band mode matched for another 480,000. Each 5×4 baseline measurement used ten rounds with 25 warmup and 150 timed blocks per state. With A2 metering off, P50 went from 45.95 to 46.00 µs and P99 from 78.95 to 72.45 µs. With metering on, P50 went from 60.25 to 59.35 µs and both P99 results were 147.55 µs. These short shared-host measurements do not establish a sustained speed improvement.

These objective checks cannot establish listening preference. Real speech, gaming and meeting sessions, device latency, system-wide resource use and endurance remain unverified. A default recommendation would require loudness-matched blind testing with authorized material.

## Reproduce

Run from the repository root. For the hidden desktop entry point see [isolated checks](verification.md#desktop-checks).

```powershell
node tests/desktop/browser.mjs --audition-only
cmake -S apps/native -B .private/eq-build -A x64
cmake --build .private/eq-build --config Release --parallel 1 --target fw_dynamic_eq_tests fw_ducking_tests fw_listener_tests fw_audition_tests
ctest --test-dir .private/eq-build -C Release -R 'dynamic_eq|ducking|listener|audition' --output-on-failure
& ./.private/eq-build/Release/fw_dynamic_eq_tests.exe
& ./.private/eq-build/Release/fw_ducking_tests.exe --bench
```
