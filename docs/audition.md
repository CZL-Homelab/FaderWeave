# Loudness matching in Interview

[简体中文](audition.zh-CN.md) · [A2 metering](programme-meter.md) · [Sound and routing](sound-and-routing.md)

With the desktop mixer stopped, choose **Interview → Submix · Compare A/B**, pick a B trial and select **Lock & match**. Select any card to switch the private in-memory bus and see its sample peak envelope. Tab, Space and Enter also work. The continuous meter can stay off.

**This comparison is silent.** It uses only the five built-in synthetic sources. It reads no live audio, devices or files. Selecting B cannot apply the preset to the mix or send preview samples to playback, stream, call, recorder or phone. Use the results to judge levels and headroom. Listening tests remain separate.

The table covers A2. Choose Independent submix to [switch listeners](listener-submix.md). All three guest versions exclude self and the unverified return first.

| Version | A2 bus effects |
| --- | --- |
| Dry | Bypass only the bus effects. Keep input processing, send inserts, channel mode and the final sample limiter. |
| A Current | Keep the rehearsal chain. The stock A2 has no bus inserts, so A initially matches Dry. |
| B Trial | Replace the A2 bus effects with one of eleven [graph presets](../packages/routes/workflow.mjs). The default is Program · Bus. Alternatively, keep A2 effects and choose an [independent submix with optional true-peak protection](programme-submix.md). |

## Matching rules

1. Copy the effective rehearsal sends, processing and modes. Each render has its own generator, mixer and history. Warm up for 500 ms and keep the next 144,000 stereo frames at 48 kHz. This range is independent of the continuous meter. Reuse the dry render when A2 has no bus inserts.
2. The [comparator](../apps/native/audio/audition.cpp) drops each declared processing delay, takes the common interval and rounds its duration down to whole 100 ms hops. It accepts up to 48,000 frames of compensation per path. Current inserts have no extra fixed pipeline latency. Intentional echoes and reverb remain intact. External output synchronization delays stay outside this bus. No result is selectable if less than 400 ms remains, any path is silent or gated, or the data is invalid.
3. Use the [same meter](../apps/native/audio/programme.cpp) for integrated loudness I in LUFS and estimated true peak P in dBTP. Target the lowest of the three values of `I + min(0, −1.1 − P)`. Each trim is the target minus that path's I. Only attenuation is allowed. The private bus reserves an extra 0.1 dB. The final sample limiter remains at −1 dBFS.
4. Remeasure every changed path. Retain the first measurement for an untouched reference. Flush the interpolator tail without extending the loudness window. Reject the match if any estimate exceeds −1 dBTP, a path falls below the gate or the spread exceeds 0.5 LU. Round only after acceptance.

The [desktop bridge](../apps/native/audition_bridge.cpp) owns one cancellable job with no queue or extra timer. A switch changes only the selected native buffer. The UI receives three summaries and a 48-bin peak envelope for the selected path. Bar height follows the square root of amplitude. Results wait for the foreground. Closing, stopping, changing presets or editing the mix invalidates stale results. Workers check cancellation at block boundaries. Run and request identifiers prevent replies from leaking into a later comparison.

## Dual-mic gain sharing

Stop the mix and start **Interview**. While it is running, open **Dual-mic gain sharing** to compare each mic’s RMS in dBFS with sharing off and on. Press again to collapse it. This silent example runs when you open it or change a setting. It uses no rehearsal channels, guests, music or devices and leaves the loudness match intact.

Six consecutive 10 ms blocks use synthetic 300 Hz and 500 Hz tones at 48 kHz. By default each detector takes the larger of the current RMS and half its previous level. When both compete, squared gains follow the detected power ratio with a minimum share of 1/16 per mic. A single active mic keeps unity gain. A hard mute immediately clears that mic’s detector.

Try **Minimum linear gain** at 50% instead of 25%. Mic 2 now loses about 6 dB in the quiet row. **Detector level kept per block** sets how much history survives each 10 ms step. Try 0% and 87.5% and compare the reopening row. **Mic 2 input gain** changes the synthetic level before detection. **Reset example** restores the defaults. Closing the example discards these settings.

- With the defaults, equal talkers each drop about 3 dB. In the quiet example mic 2 keeps a quarter of its linear gain, a drop of about 12 dB.
- Check the pause, mute and reopening rows. Silence reads −∞. Muting mic 1 stops it from attenuating mic 2. Changes in dB use unrounded RMS ratios. The RMS values are levels in dBFS, independent of the LUFS match.
- These measurements describe levels. Acoustic bleed, quiet speech intelligibility and listening quality still need room tests.

## Initial synthetic checks

These results cover `5fe938b`. See the [submix measurements](programme-submix.md) for the follow-up and new branch costs.

Windows x64, MSVC Release, 2026-12-29. These results cover the specified fixtures and builds.

- An impulse at frame 5,200 with prefixes of 0, 37 and 480 frames aligned with a residual error of zero frames. The common interval was byte-identical. A 399.98 ms clip failed and 400 ms passed. Other cases include silence, signals below the gate, nonfinite values and a change in gating after attenuation.
- Two adjacent 0.88 samples at the end required 2.0963 dB of shared attenuation. The highest remeasured peak was about −1.1000 dBTP. The existing [meter tests](../tests/desktop/programme_tests.cpp) separately cover inter-sample peaks at 12 kHz.
- The [bridge regression](../tests/desktop/audition_tests.cpp) switched from A to B and then to Dry. After each switch, it rerendered the effective plan against the original. Four post-limiter outputs including the recording tap, 75 blocks each at 480 frames per block, produced 288,000 byte-identical stereo frames across the two comparisons. This test created no recording file.
- The hidden Windows self-test matched and switched paths through the shipping desktop UI and bridge. [Headless checks](../tests/desktop/audition_checks.mjs) cover both languages, keyboard controls, stale results, cancellation and restart. Real playback, hardware latency, receiving endpoints, endurance, the full standards suite and other operating systems remain unverified.

### Cost

The benchmark uses five synthetic inputs, four outputs, a −3 dB insert on the first send to A2, a −6 dB bus insert and the Program preset for B. The three readings moved from −25.7788, −31.7788 and −24.8007 LUFS to about −31.7788 LUFS. The unrounded spread was below 0.000001 LU. The highest estimated true peak was −23.6376 dBTP. This measures relative agreement within one algorithm. See [meter limitations](programme-meter.md).

Four sets of five measurements ran in original, optimized, optimized, original order. Skipping the redundant pass on unchanged reference samples reduced median render and verification time from 154.03 to 137.99 ms for all three paths. The optimized range was 132.12–144.49 ms. A thousand native switches with one frame read each took a median of 14.55 µs total, excluding UI and messaging. The three retained PCM buffers contain 3,456,000 bytes. Rendering also uses a temporary mixer and meter. These figures exclude process overhead and end-to-end latency.

With comparison closed, the [5×4 synthetic benchmark](../tests/desktop/programme_bench.cpp) ran in both orders against `704bf98`. Each mode had ten rounds, with 50 warm-up blocks and 500 timed blocks each. Values are medians of round percentiles in microseconds per block, covering the generator, mixer and optional continuous meter.

| Continuous meter | Build | P50 | P95 | P99 |
| --- | --- | ---: | ---: | ---: |
| Off | Previous | 40.80 | 51.45 | 86.75 |
| Off | Current | 40.05 | 48.75 | 72.95 |
| On | Previous | 97.80 | 124.80 | 216.20 |
| On | Current | 98.80 | 121.95 | 168.85 |

A2 checksums agreed across all runs, with zero resyncs and no timed block exceeding 10 ms. Median P50 increased by 1 µs with metering enabled and fell by 0.75 µs with metering off. Scheduling noise in short runs limits any conclusion about sustained performance or power consumption.

## Reproduce

Prepare a [device-free desktop build](verification.md#desktop-checks) in Release mode and install test dependencies with Node 24. Run from the checkout root.

```powershell
cmake --build .private/windows-x64 --config Release --target fw_audition_tests fw_programme_tests fw_programme_bench
.\.private\windows-x64\Release\fw_audition_tests.exe
.\.private\windows-x64\Release\fw_audition_tests.exe --bench
.\.private\windows-x64\Release\fw_programme_tests.exe
.\.private\windows-x64\Release\fw_programme_bench.exe
node tests/desktop/browser.mjs --audition-only
```
