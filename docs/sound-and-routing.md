# Clearer speech and a mix for each listener

[简体中文](sound-and-routing.zh-CN.md) · [Current canvas](node-studio.md) · [Multi-device roadmap](multi-device.md)

**ComfyUI sets the canvas interaction baseline.** Reproduce each upstream gesture against a pinned revision first. Reuse compatible upstream source with notices and matching tests. Add audio features after matching the original operation. Record remaining differences and evidence in the [checklist](canvas-verification.md). Preserve hard mute, feedback prevention and explicit device and recording consent.

**One audio canvas is the development priority.** Use the mixer for live controls and the graph to assemble and inspect audio paths. Every sound proposal below belongs on that canvas. See [milestones](architecture.md#next-milestones).

The [regression suite](canvas-verification.md) covers camera stability, resizing, equal-gap guides, the selection toolbar, Select and Hand, focus transitions, overlapping frames and group pins. On one send or bus, a shared reroute keeps its branches together. Check the affected ports and outputs before changing the source. One undo restores the cables and their bends. Shared signal taps across sends still have independent layouts.

| Priority | Scope | Acceptance |
| --- | --- | --- |
| P0 · 0.11 development | [ComfyUI-style interactions](node-studio.md) with inline processors, ports, parameters, frame controls, compact strips and two-way navigation. | Follow a mic to a call, add a parallel branch, toggle a group twice, restore mixed states and undo without undoing a later mic mute. |
| P1 · Gesture verification | The [canvas checklist](canvas-verification.md) covers click and drag patching, batch previews, marquee, collapse, pinning, copying, reroutes and the minimap. Verify navigation modes, smart guides, geometric groups, reusable templates, appearance and incremental drawing against the pinned baseline. | Compare with the [official shortcuts](https://docs.comfy.org/interface/shortcuts). Record task outcomes with new and experienced users. Check mixed DPI, narrow screens, foreground, recovery and frame cost. |
| P2 · Capacity | Use [offline checks](p2-interface-boundaries.md) for sources, monitor mixes, effect reuse and synchronized recording. Separate stable channel identities and sparse routing from the fixed matrix. | Today the limit is eight inputs and eight outputs. Measure synthetic 16, 32, 64 and 128 channel scenarios. Bound resource use and preserve mute, stop and rollback under load. |
| Stable release | Hardware checks throughout development | Verify actual delivery, unplug, sleep and resume, scaling, endurance and rollback before assigning a release date. |

| Situation | Desired result | Easy failure to miss |
| --- | --- | --- |
| Streaming a game | Music makes room for the host on stream. Game audio in the headset stays unchanged. | Typing into a muted mic must leave the music steady. Muting one mic keeps teammates and the player audible. |
| Joining a call | Quiet speech stays intelligible, fan noise recedes and word endings sound natural. | Check soft speech, sibilants, sudden laughter and both sides speaking at once for missing syllables, clipping and echo. |
| Interviewing several guests | Set headphones, program and each guest return independently. Keep separate tracks for editing. | A guest must never hear their own voice via reverb, delay or a parallel branch. Keep them in the program. |

Studio now compares two [saved V1 groups](node-studio.md) by section and local node ID. You can focus on one section or hide layout and style changes. The [Windows player](media.md) explains source limits before the mix starts. Both previews are read-only. Capacity tests use concentrated and rotating eight-input patterns. Live capacity stays at 8×8.

## Where we start

The [0.9 canvas](node-studio.md) has 24 processors, 11 templates, stereo graphs on individual sends and buses, dry/wet comparison and one post-limiter recording. The [final limiter](../apps/native/audio/mixer.cpp) controls sample peaks at −1 dBFS. True peaks between samples need a separate measurement. The two-input mixer combines branches within one graph. Freely routable sidechain ports and shared auxiliary returns are future work.

The [0.10 canvas](node-studio.md#live-echo-and-short-convolution) adds two-tap echo and short convolution on a send or bus. The separate B preview can build listener-specific wet returns. It never writes back to the live graph.

Use the [Potato manual](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=97) to understand the mixer's controls. Source builds after 0.10 can convert [selected XML settings](desktop.md#compatibility) into editable effects. A future preview should classify every field as **preserved, approximate, needs a choice or unsupported**. Offer a copy for listening comparisons. Leave the XML, existing scenes and shortcut targets intact. Keep the engine stopped for device review.

## 1. Make comparisons trustworthy

- **Match loudness.** On an isolated audition bus, compare the dry signal, current chain and candidate on the same authorized excerpt. Lock the range, align processing delays and attenuate the louder version using integrated loudness. Preserve peak headroom. Aim for a difference ≤ 0.5 LU. Report when there is too little audio to match. Switching must leave stream, call and recording levels unchanged.
- **Show what changes.** Display sample peak, true peak (dBTP), momentary, short-term and integrated loudness (LUFS), gain reduction and added latency per path. Follow [ITU-R BS.1770](https://www.itu.int/rec/R-REC-BS.1770/en) and [EBU Tech 3341](https://tech.ebu.ch/docs/tech/tech3341.pdf). Record the editions and check the specified tolerances with the [EBU test set](https://tech.ebu.ch/publications/ebu_loudness_test_set). Evaluate [libebur128](https://github.com/jiixyj/libebur128/blob/master/README.md) as an independent cross-check. Choose loudness targets per destination.
- Interview now has a [read-only A2 meter](programme-meter.md) and [loudness matching on a private in-memory bus](audition.md). Compare the dry path, current chain and one of eleven presets on a three-second synthetic clip. Only measurements and an envelope are displayed. Listening tests, the full reference suite and endurance checks remain open.
- The silent B path supports [submix faders and lookahead true-peak protection](programme-submix.md). Each input can follow, offset or use an independent level. Protection defaults off and adds 5 ms only to B on A2.
- **Signal path → By listener** compares sends, stereo matrix gains and blocking reasons across two outputs. Filter for differences and warnings. Only Interview identifies guests for isolation. [Per-listener previews](listener-submix.md) cover all four synthetic Interview destinations. Phone and tablet previews remove self and the unverified OBS return before computing effects for Dry, A and B. Unknown bus links block the preview. Shared processing across paths and live guest feeds remain open.
- [Voice-triggered music ducking](music-ducking.md) is available on synthetic B previews and defaults off. Each listener has independent keys, gain and release history.
- [500 Hz dynamic EQ](dynamic-eq.md) has synthetic comparisons with bypass and full-band ducking for levels, phase, harmonics and mute recovery. Blind listening remains open.
- [Shared voice reverb](voice-room.md) adds independent sends and one wet-only return per listener in the silent B preview. Impulse checks cover pre-delay, decay, stereo routing and mute. Guest tests include the wet path.
- [Two-tap echo](voice-echo.md) runs independently alongside reverb in the synthetic B preview. Tests cover both stereo directions, separate feedback, shared-tail resets, guest exclusion and a single dry contribution.
- [Short convolution](voice-ir.md) compares a fixed, sparse 2×2 impulse response with algorithmic reverb in the silent B preview. It defaults off. The synthetic trial checks timing, invalidation, listener isolation and cost. Longer dense responses, authorized room files and listening tests remain open.
- [Dual-mic gain sharing](audition.md#dual-mic-gain-sharing) compares six pairs of synthetic blocks in Interview. You can vary the gain floor, detector release and mic 2 input gain. Local microphone selection and listening tests remain open.

## 2. Give one microphone three paths

| Destination | Processing to try | Acceptance |
| --- | --- | --- |
| Self-monitor | Direct low-latency path with optional high-pass and light compression | Enabling lookahead, noise suppression or reverb on stream adds no wait to monitoring. |
| Game chat and meetings | Compare the built-in three-band reducer, gentle expansion, [RNNoise](https://github.com/xiph/rnnoise) and [DeepFilterNet](https://github.com/Rikorose/DeepFilterNet) individually against bypass | Use clean speech, fan noise, typing and a reflective room. Log damage to first and last syllables, sibilants and added frame delay. Keep voice denoisers off music by default. |
| Broadcast and podcasts | Dynamic EQ, de-essing, compression, optional ambience and independent loudness targets | Recommend a preset only after a loudness-matched blind win within the latency and compute budget. Keep one-action reset. |

Test acoustic echo cancellation separately for speakerphone use. Following the [WebRTC processing interface](https://webrtc.googlesource.com/src/%2B/8ba5861f7e654cf5e5683c3ba38cab3eaf6ce8ab/modules/audio_processing/include/audio_processing.h), supply a time-aligned reference from the actual speaker feed. Disable with a warning when that reference disappears or the device changes. Test double talk for lost near-end speech. Avoid applying cancellation twice with a meeting client. Excluding a guest from their digital return cannot eliminate room echo.

Borrow the separate **speech, background noise and overall quality** ratings from [ITU-T P.835](https://www.itu.int/ITU-T/recommendations/rec.aspx?rec=p.835). Blind and randomize authorized Mandarin and English excerpts. Report paired scores, listener and clip counts and confidence intervals per scenario. Include 0.9 and bypass as controls. Keep current defaults if overall preference is inconclusive, clean speech regresses or more syllables vanish. Review provenance, licensing and cost for code, models and weights separately before deciding what to distribute after offline trials.

## 3. Route by listener

Right-click a canvas input and choose [Preview sends](listener-submix.md#preview-sends-from-one-input). You can also start from an input row in **By listener**. Reverse several sends or try different send gains to compare gate changes and stereo gain differences. The preview uses a temporary copy and discards it on exit. Check actual sound at the receiving end separately.

**Select the listener, then adjust what they hear.** Drawing on [RØDE's custom submixes](https://help.rode.com/hc/en-us/articles/9011992585743-Why-Custom-Routing-in-Submixes-is-Essential-for-R%C3%98DECaster-Pro-II-and-R%C3%98DECaster-Duo), select headphones, call, program or a guest to show the levels sent to that destination. Offer linked levels, relative offsets and independent faders. Trace a source through direct paths, effect returns and sidechain triggers. Preview who gains or loses a feed. Keep the last valid mix until approval.

```mermaid
flowchart LR
    V["Host mic · mute"] --> S["Voice chain"] --> P["Program mix"]
    S -. Detector only .-> D["Dynamic EQ on music"]
    M["Player · mute"] --> D --> P
    M --> H["Host headphones"]
    G["Game"] --> H
    G --> P
```

1. **Clear space for speech.** Start with [OBS-style ducking](https://obsproject.com/kb/compressor-filter), then compare [externally triggered dynamic EQ](https://www.fabfilter.com/help/pro-q/using/dynamic-eq) that attenuates only competing bands in the music. Show the key source, maximum cut, attack and release. Test in-band attenuation, out-of-band changes and recovery with separated tones. The detector must never mix mic samples into the player. On mute, clear detector history and release smoothly without reacting to any further sound from the muted mic.
2. **Share ambience.** Following [Ardour's aux sends](https://manual.ardour.org/signal-routing/aux-sends/), let monitors tap before the fader and effects follow the fader. Both obey source mute. Start with wet-only returns, independent pre-delay, decay time and multi-tap delay. Then compare [convolution and algorithmic reverb together](https://www.ableton.com/en/packs/hybrid-reverb/). Measure first reflection, tail length and stereo routing with impulses. Use only authorized local room responses. Silence the wet branch on load failure.
3. **Handle interviews.** Generate a mix-minus per guest. Track source membership through the graph and exclude that guest from every direct and indirect path back to them. Recompute a return without the guest when necessary. If isolation fails, close that wet route and explain why. Then evaluate [multi-mic gain sharing as used by Allen & Heath](https://support.allen-heath.com/hc/en-gb/articles/45947145797265-SQ-Automatic-Microphone-Mixer-AMM) on selected speech mics in the same room. Check one talker, interruptions and pauses for lost quiet voices. Exclude music and remote returns by default.

## 4. Reuse chains on the same canvas

The [quick panel](quick-panel.md) in 0.10 shows a combined peak or separate left and right peaks alongside mute and gain. A read-only gain reduction card now reports the channel compressor's actual reduction per input, and each compressor card in the FX canvas reports its node's actual reduction; both show No data while the compressor is off, reset, bypassed or unavailable.

- Save Voice, Music ducking or Room templates with versions. Insert each copy as visible processors and wires inside a frame. Preview upgrade differences and keep numeric entry, keyboard access, bypass and reset. Moving and renaming frames leave the sound intact.
- Separate audio, sidechain and read-only meter ports. Compile the visible topology and check cycles, channels, delay, memory and existing node limits. Share work only across **identical inputs and processing state on one clock**. At a join, compensate processing latency while preserving intentional echo and pre-delay. Align parallel direct paths to within one sample in an impulse test.
- Add program plus isolated recording taps that obey mute. Require local track selection and confirmation for every take. Test timestamps, equal duration, slow or full storage and disconnect recovery. Extend to [network microphones and configurable virtual cables](multi-device.md), then evaluate explicit multichannel layouts and external hardware round trips. Phone control grants exclude capture, recording and topology changes.

## Checks for every stage

| Area | Proposed acceptance test |
| --- | --- |
| Compatibility and isolation | Run distinguishable [interview, game and meeting signals](virtual-testing.md) through mute, solo, reconnect, switching and undo. With new features disabled, existing scenes match baseline samples. From the first block rendered after a single-source mute applies, cut that source's new samples, history and recording branches. Never replay buffered speech on unmute. Preserve other routes. If shared state cannot be split, clear it and flag the truncated tail. Check downstream buffers separately. |
| Compute headroom | Use matched Release builds on one host at 48 kHz, 8 × 8, 480 frames per block. Run the [mixer](../tests/desktop/mixer_bench.cpp) and [effects](../tests/desktop/effects_bench.cpp) benchmarks five times. Check checksums and resyncs. Report median and worst run P99 for effects. Initial P99 targets are under 25% of the block for voice plus master and under 50% for the standard 64-node graph workload. Test new models and parallel graphs separately. Warn or reject over-budget changes before replacing a working mix. |
| Live performance | With permission, test [supported Windows buffer periods](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/low-latency-audio) on isolated hardware. Run 30 minutes each in foreground, tray and phone-connected modes. Report process-tree CPU, memory, dropouts and resyncs. Aim for zero steady-state dropouts and unexpected resyncs. Measure monitor round trip by loopback. Verify mute and mix-minus at the receiving endpoints. Document hardware, drivers, buffers and conditions. |
| Comparative claims | Against 0.9 or another mixer, match input material, routes, devices, comparable processing, sample rate, buffers and output loudness. Report trade-offs in listening quality, latency and cost separately. Label simulations and limit any claim to the tested scenario. |

### What would count as an improvement over Potato?

Start with a game chat mix in the tray. Send voice to chat, game and chat return to headphones, and all three to program. Compare the same flat mix first. Test comparable processing separately. Alternate run order across five paired trials. Include helper processes and report driver costs separately.

Aim for at least 10% less median process-tree CPU time per minute than Potato, with no increase in P95 monitor round-trip latency, dropouts or routing errors. Repeat with the canvas visible. Benchmark against 0.9 as well so an improvement over another mixer cannot hide a regression. Publish a draw when the difference falls within run-to-run variation. Judge sound separately in the blind test.

These are proposed project targets. Begin each stage with synthetic signals. Obtain separate permission for recording and hardware trials. Publish synthetic fixtures only. Research links inform the design. No candidate libraries or models are bundled by this proposal.
