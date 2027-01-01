# Preview a submix for each listener

[简体中文](listener-submix.zh-CN.md) · [Programme levels and protection](programme-submix.md) · [Compare A/B](audition.md) · [Roadmap](sound-and-routing.md)

With the desktop mixer stopped, choose **Interview → Submix · Compare A/B → B trial → Independent submix**. Set **Listener** to **A3 · Phone monitor**, lower the tablet fader and select **Lock & match**. Switch to A4 to adjust the phone separately. The tablet setting returns when you select A3 again. Reset affects only the current listener. Closing the comparison or stopping Interview discards every draft.

**This analyzes three seconds of synthetic audio in memory, silently.** Choosing a listener sends no audio to a phone or tablet and leaves the original routing intact. The rehearsal's echo warnings still apply. Real devices, network returns, acoustic echo and listening quality remain unverified.

| Listener | Eligible inputs for Dry, A and B | Extra delay on B |
| --- | --- | --- |
| A1 local monitor | Original sends, including an open OBS return | 0 frames |
| A2 programme, default | Original sends, retaining both guests | 0 by default, 240 frames with lookahead |
| A3 phone monitor | Host, tablet and player | 0 frames |
| A4 tablet monitor | Host, phone and player | 0 frames |

Mutes, solos, sends and effects still gate those inputs. The continuous meter and eleven trial presets stay on A2. Follow, Offset and Independent faders adjust the B copy only.

Enable [Duck music under speech](music-ducking.md) to try voice-triggered attenuation on this listener's B copy. Only eligible voices can lower the player. It defaults off.

## Check one output in Studio

Open **Signal path → By listener** or select an output and choose **By listener** in its channel details. Pick an output to see every input, including hidden strips. Each row shows the send setting and either the left and right matrix gains in dB or the first closed gate. The gains include pan and the input, send and bus faders. A hard pan can silence one side. A combined gain below −60 dB can still pass signal. The panel reads the current configuration even when stopped. It does not start a comparison, open devices or change the mix.

Choose a second output under **Compare with** to line up both paths for each input. **Differences and warnings only** keeps changes in send level, closed gate, left and right gains or Interview exclusions. A warning stays visible even when both paths match. Choose **Single output** to return. Use **Preview sends** on a row to try changes for that input. The gain field for the first output gets focus when available.

Read **Isolation** separately. For example, enable the phone’s own send to A3 in Interview. The matrix can show a gain while the private A/B trial still excludes the phone. The trial also excludes the entire OBS return on both guest outputs. A1 and A2 have no such filter. A normal device, an alias and a Silent test slot cannot establish who is listening. Studio cannot remove one person from a mixed application or loopback source. Check the receiving end separately.

## Preview sends from one input

Right-click an input on the canvas and choose **Preview sends**, or open **Signal path → Preview sends**. Check an output to reverse that send in a temporary copy. Select several to compare different destinations. The counts cover added and removed sends, including ones blocked by mute, another solo, an effect or an unassigned slot.

Enter a send gain from −60 to +12 dB under the checkbox. This replaces the send setting in the copy. Leave it blank to follow the current value. Gain alone never connects a send. At −60 dB it passes no signal. An invalid value hides the proposed results until corrected.

The table shows left and right matrix gains in dB or the first closed gate. The output name shows whether a proposed edit opens, closes or leaves the path blocked. For two open paths it shows the left and right level change in dB. A dash marks a silent side with no ratio. In Interview, try the phone input and A3. The warning flags a possible return to the same guest. The private A/B exclusion still applies only to the comparison. Reset, change input or leave to discard the choices. The preview never applies them or starts audio. Verify delivery at the receiving end.

## Preventing self-return

1. The [Interview model](../apps/studio/interview.mjs) checks five fixed sources, four destinations and 20 input-major sends. The native generator assigns independent signals by slot. Display names play no part in identification. The UI cannot override the exclusions.
2. The [native renderer](../apps/native/audio/audition.cpp) zeros both channels of the guest and input 4 on a private copy of the effective matrix. A3 excludes inputs 2 and 4. A4 excludes inputs 3 and 4. OBS could return a guest through A2, a group, a delay or other external processing. Even a currently closed A2 send cannot prove the return clean. Quarantining the entire OBS feed also removes any other voices in it.
3. Each render starts with fresh send and bus state. Delay, reverb, parallel mixes, limiting, loudness targets and peak envelopes never inherit another listener's samples or history. An all-silent result exposes no selectable clip. A may reuse the isolated Dry render when there are no bus effects.
4. Inserts can only refer to nodes within their own send or bus. The [bridge](../apps/native/studio_bridge.cpp) rejects submix previews with unknown paths, inter-bus links or unsupported sidechains as `unsafe`. Output synchronization acts downstream of the comparison tap. Arbitrary nested groups remain unsupported.
5. Each of four drafts holds up to five fader settings. Only Lock & match starts the existing single cancellable job. No new timer or background listener is required. Switching clears the result immediately. A job still winding down yields a busy response so the user can retry. The UI checks run, request, listener and exclusion mask before accepting results. Recording taps, scene data, macros and remote capabilities remain unchanged.

## Offline checks

2026-12-29, Windows x64, MSVC Release, 48 kHz, sequential local runs. The [listener tests](../tests/desktop/listener_tests.cpp) exercise 32 possible input subsets per listener with eight variations elsewhere, for 1,024 matrices.

- Both guests returned directly and through a second in-memory mixer's A2 output fed to the OBS slot. Each unprotected control carried the signal. Across all four protected paths, 153,600 stereo frames including tails were exactly zero.
- Forced-open self and OBS sends with parallel delay and reverb left the other guest adjustable. Dry, A and B matched manually disconnected reference paths byte for byte across 864,000 frames. Loudness, peak and envelope values also matched.
- [Bridge tests](../tests/desktop/audition_tests.cpp) cover cancellation, switching, stale selections, malformed fields, unknown routes, recovery and stop. Five additional selections each compared four outputs across 75 blocks of 480 frames. All 720,000 frames at the recorder's post-limiter tap were byte-identical. No recording was started.

| Three-second preview | Median of 5 | Slowest |
| --- | ---: | ---: |
| A1 | 43.52 ms | 47.34 ms |
| A2 | 44.13 ms | 49.44 ms |
| A3 | 43.93 ms | 54.11 ms |
| A4 | 43.88 ms | 54.67 ms |

All sends open, host down 6 dB on B, no inserts, lookahead off. Five rotating rounds per listener. The largest remeasured spread was 0.00000025 LU. Checksums were stable for each listener. The three clips for one selected listener hold 3,456,000 bytes of samples, excluding allocator, effect state and process overhead.

| Original mix per 10 ms block | Baseline `3c33eff` P50 / P95 / P99 | Current P50 / P95 / P99 |
| --- | ---: | ---: |
| A2 metering off | 35.85 / 41.50 / 67.90 µs | 37.00 / 40.60 / 60.85 µs |
| A2 metering on | 45.75 / 58.45 / 97.00 µs | 47.35 / 58.50 / 97.55 µs |

Ran `fw_programme_bench` in old, new, new, old order. Each version and meter state had ten rounds of 50 warmup and 500 timed blocks. Values are medians of round percentiles. All 20,000 timed blocks finished within 10 ms. All output checksums were `2903791419`. These synthetic timings do not establish device latency, endurance or whole-system resource use.

The original A2 effects preset path ran in the same order using `fw_audition_tests --bench`, ten trials per version. Median render and verification time went from 68.15 to 68.30 ms. The median for 1,000 selections went from 14.45 to 12.75 µs, with identical sample checksums. Overlapping timing ranges preclude inferring an overall speedup.

## Reproduce

Run from the repository root. The example uses a Windows multi-configuration build. See [device-free desktop checks](verification.md#desktop-checks) for the hidden host test.

```powershell
node --test tests/listeners.test.mjs tests/control.test.mjs
node tests/desktop/browser.mjs --audition-only
cmake -S apps/native -B .private/listener-build -A x64
cmake --build .private/listener-build --config Release --parallel 1 --target fw_listener_tests fw_audition_tests fw_programme_bench
ctest --test-dir .private/listener-build -C Release -R 'listener|audition' --output-on-failure
& ./.private/listener-build/Release/fw_listener_tests.exe --bench
& ./.private/listener-build/Release/fw_audition_tests.exe --bench
& ./.private/listener-build/Release/fw_programme_bench.exe
```
