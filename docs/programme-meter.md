# A2 programme meter in Interview

[简体中文](programme-meter.zh-CN.md) · [Compare A/B](audition.md) · [Sound and routing](sound-and-routing.md) · [Verification](verification.md)

With the desktop mixer stopped, choose **Interview → Measure loudness**. The same meter appears above the graph and mixer. It reads the programme mix from the synthetic rehearsal after the final sample limiter on A2. The rehearsal opens no microphone, playback device or recording file. The meter starts off and only the desktop window can enable it.

| Reading | Interpretation |
| --- | --- |
| Sample peak and estimated true peak | Hold the highest absolute sample and interpolated peak across both channels since activation or reset. The estimate changes colour at 0 dBTP. Peaks can occur between limited samples. |
| Momentary and short-term | Moving loudness over 400 ms and 3 s respectively. A dash means the window is filling. Silence settles to negative infinity. |
| Integrated | Gated loudness since activation or reset. “Gated” means no block qualifies. Silence preserves earlier eligible blocks. |

**Reset** starts a fresh measurement. Closing and reopening the meter does the same. Ending the rehearsal releases its state. The measurement continues in the background and the visible page waits for fresh data on return. A display interruption clears stale numbers. Missing audio frames, nonfinite samples or a mixer resync invalidate the measurement until reset. Elapsed time counts rendered samples and may differ from wall time.

## Implementation and limits

- The [core](../apps/native/audio/programme.cpp) follows the measurement design in [ITU-R BS.1770-5](https://www.itu.int/rec/R-REC-BS.1770-5-202311-I/en) and [EBU Tech 3341, November 2023](https://tech.ebu.ch/docs/tech/tech3341.pdf). It sums the energy of two independently K-weighted channels at 48 kHz. Results update every 100 ms of audio. Integrated loudness uses 400 ms blocks with 75% overlap, an absolute gate at −70 LUFS and a relative gate 10 LU below the absolute-gated mean.
- The meter keeps 30 energy slices and a fixed histogram of actual energy sums and counts in 0.01 LU bins. It uses the mean of the bin crossing the relative gate to decide inclusion. Near-threshold results can differ from exact per-block gating. Bin width does not bound the measurement error.
- The peak estimate uses original samples and three 32-tap Blackman-windowed sinc phases at an effective 192 kHz. Filter history carries across blocks. The output gets no additional gain or lookahead. Frequency, boundaries and interpolation phase can affect the estimate.
- The [session](../apps/native/audio/session.cpp) allocates on demand on the control thread at activation or reset. Only the latest pending request survives. The meter runs on the existing probe worker. Run and reset identifiers protect the display from old values. No new persistent thread, timer or runtime dependency is required.

## Synthetic results

These figures describe `704bf98`. The [submix follow-up](programme-submix.md) reuses the detector, checks the four-phase implementation and updates the timing and memory measurements.

Windows x64, MSVC 19.44 Release. FFmpeg 7.1.1 with the `ebur128` filter independently measured equivalent synthetic stereo inputs. Its display rounds to tenths. These local checks used in-memory input and discarded the output. The product does not depend on FFmpeg.

| Input | Measured | Reference | Absolute difference |
| --- | ---: | ---: | ---: |
| 1 kHz, amplitude 0.1, momentary at 400 ms | −19.9936 | −20.0 | 0.0064 LU |
| Same signal, short-term at 3 s | −19.9933 | −20.0 | 0.0067 LU |
| Amplitude drops to 0.001 at 3 s, short-term at 6 s | −59.6918 | −59.7 | 0.0082 LU |
| Same transition, integrated at 6 s | −20.216 | −20.2 | 0.016 LU |
| 12 kHz, amplitude 1.1, phase π/4, 10 ms fade-in, integrated at 500 ms | 4.1431 | 4.1 | 0.0431 LU |
| Same 12 kHz true peak, compared with theoretical amplitude | +0.8287 | +0.8279 | 0.0008 dB |

The 12 kHz signal fed directly to the meter reached −2.1825 dBFS sample peak. FFmpeg reported +0.8 dB true peak. A 600-second synthetic 1 kHz run measured −19.9933 LUFS integrated. A single meter occupied 129,376 bytes. Old and new instances can briefly coexist on reset. Across 250 blocks per output on four buses, enabling, resetting, muting A2 and disabling the meter produced sample-identical output to the unmetered control.

### Cost

Five inputs, four buses, 480 frames per 10 ms block. We took five reference runs against the core at `1d194e6`, then alternated order in five on/off pairs in this build. Each run warmed up 50 blocks and timed 500 including tone generation and mixing. UI, thread waits and drivers are excluded. Each percentile below is the median of per-run percentiles in µs/block.

| Mode | P50 | P95 | P99 | Worst P99 | Maximum |
| --- | ---: | ---: | ---: | ---: | ---: |
| Baseline | 40.9 | 44.7 | 85.6 | 106.1 | 225.9 |
| Off | 40.1 | 40.7 | 55.4 | 115.2 | 330.9 |
| On | 96.3 | 128.6 | 212.6 | 233.3 | 327.7 |

All runs had the same A2 checksum, zero resyncs and no timed block over 10 ms. Enabling the meter added 56.2 µs/block at P50. Disabled and baseline results were within short-run variability. Hardware, power, endurance, the full [EBU test set](https://tech.ebu.ch/publications/ebu_loudness_test_set) and standards compliance remain unverified.

### Reproduction

Follow the [desktop checks](verification.md#desktop-checks) for a Release build. In an isolated checkout with Node 24, run the commands below. Adjust the build directory for a portable-core build.

```powershell
npm ci --ignore-scripts
node tests/desktop/browser.mjs --programme-only
cmake --build .private/windows-x64 --config Release --target fw_programme_tests fw_programme_bench
.\.private\windows-x64\Release\fw_programme_tests.exe --extended
.\.private\windows-x64\Release\fw_programme_bench.exe
```

[Meter tests](../tests/desktop/programme_tests.cpp) cover silence, transitions, inter-sample peaks, counter boundaries, gaps and output identity. The [benchmark](../tests/desktop/programme_bench.cpp) emits per-run CSV. [UI checks](../tests/desktop/programme_checks.mjs) cover both languages, keyboard access, stale data, reset and stop. The hidden desktop self-test exercises the real bridge with generated signals.
