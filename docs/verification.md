# Verification guide

[Home](../README.md) · [中文首页](../README.zh-CN.md) · [Native probe](../tests/native/README.md)

Routine tests use synthetic data. No microphone, audio driver, conferencing account or existing Hydra profile is needed. Use a clean Git checkout for the publication check. For a ZIP without Git metadata, run `npm test` instead of `npm run check`.

## Continuous use and foreground performance

Select affected scenarios from [the engineering principles](principles.md#evidence-for-review) · [中文](principles.zh-CN.md#证据怎样算数). Use isolated synthetic workloads. Record these details in a performance report or PR.

| Evidence | Include |
| --- | --- |
| Comparison | Baseline and candidate commits, build options, platform, synthetic scene, sample rate, buffer, visible views, competing workload, warmup, duration and repetitions. |
| Cost | Enabled and disabled results for the whole process tree. Include foreground frame time or job duration, resource trends and variability. |
| Correctness | Signal checks, block timing, dropouts, mute confirmation, recovery, resource cleanup and any rollback. Separate simulated time, wall-clock time and hardware observations. |

The [mixer benchmark](#optional-mixer-benchmark) and [effects benchmark](#desktop-checks) cover specific parts of this comparison. Label missing metrics as unmeasured. A passing build alone does not establish uptime or latency.

See the [runtime audit](runtime-audit.md) · [常驻性能审查与实测](runtime-audit.zh-CN.md) for paired measurements. Run `node tests/desktop/browser.mjs --meter-bench` after installing test dependencies to count writes on steady, changing and hidden meters.

## Run locally

```sh
npm run check
npm ci --ignore-scripts --no-audit --no-fund
npm run test:browser
npm run test:studio
node scripts/build-demo.mjs
```

The console uses only Node built-ins. Browser tests use the pinned `playwright-core` package and a locally installed Chrome. In PowerShell, set `$env:FW_BROWSER = 'msedge'` to use Edge instead. The tests use an isolated headless browser. They block requests outside the two test origins and the generated demo file.

Run `node tests/desktop/browser.mjs --mute-identity-only` to follow a saved mute binding through template comparison, player source changes, cable undo and device reassignment. Two synthetic microphones share a label. The WebView stub handles every request in memory. Background key registration and sound at the receiving end still need a manual check.

| Test | What it checks |
| --- | --- |
| [Routes](../tests/routes.test.mjs) | Signal gates, fader math, independent music, echo example, unique-source selection, graph traversal, geometry and dense layouts. |
| [Hydra transport](../tests/hydra.test.mjs) | Sparse and reordered slots, atomic deltas, authentication failures, timeouts, reconnects, stale frames, interleaved route and layout changes and outbound message types. |
| [Loopback service](../tests/service.test.mjs) | Static allowlist, request boundaries, launch keys, late readers and cleanup. |
| [MCP](../tests/inspection.test.mjs) | Initialization, real stdio framing, tool arguments, opt-in live reader, separate keys and redacted responses. |
| [Browser](../tests/browser.mjs) | Fader and keyboard edits, scenes, graph movement, matrix, bilingual UI, read-only controls, inert names, loss of signal, 256 sends and the offline HTML. |
| [Studio model](../tests/studio.test.mjs) | Gate combinations, stereo coefficients, device assignment, feedback prevention, scene validation and privacy. |
| [Preset reader](../tests/preset-xml.test.mjs) | Plain XML records, syntax and size limits, malformed data, three mixer layouts, macro filtering and shortcut conflicts. |
| [Macro buttons](../tests/macros.test.mjs) | Opposite switch assignments, grouped requests, global opt-in, reserved F8, invalid actions, device changes and local scene filtering. |
| [Desktop browser tests](../tests/desktop/browser.mjs) | Embedded resources with a synthetic catalog, bilingual sizing, patch gestures, review, scene recall, stale messages, stop and observer isolation. |
| [Optional upstream tests](../tests/native/README.md) | Actual upstream DSP and Remote server in a test build, compared with the observer, browser and official MCP client. |

The browser suite covers both views at 320, 390, 768, 1024, 1280 and 1440 pixels wide and checks reduced motion. Run `node tests/browser.mjs --previews` for the browser demo images or `node tests/desktop/browser.mjs --previews` for the desktop Silent test images. Inspect every image before committing.

### Numeric entry

Slider-equivalent controls support direct numeric entry per [the numeric-entry rule](numeric-entry.md). Browser checks use synthetic data only: Enter commit, Esc cancel, rejection of out-of-range or unparsable values, disabled inputs, and re-sync after direct value writes. Real-device listening is deferred.

## Desktop checks

Run `node --test tests/build-info.test.mjs tests/inspection.test.mjs` and `npm run test:studio -- --version-only` to check manifest consistency, build channels, archive provenance, the MCP version and bilingual Help. To check incremental builds, reuse the same build directory for two commits with identical Studio sources. Rebuild and compare the commit in `resources/101.bin` to `git rev-parse HEAD`. On Windows also read the executable’s `VersionInfo.Comments`. A second build of the same revision should leave identical resources untouched.

See the [listener checks](listener-submix.md) and [dynamic EQ tests](dynamic-eq.md) for synthetic comparisons. The `--panel-pair` test switches two open pads from Silent test to Interview. It verifies that the previous slot binding expires and the locked pad cannot mute. Muting the phone guest on the second pad leaves other sends intact and invalidates the displayed comparison. A late reply cannot replace a new pending preview. A paired phone cannot edit a stale revision or an unapproved channel. Its approved unmute restores the matrix on both pads. Stopping the test ends the grant and the meter subscription.

After a Release build, run `cmake --build .private/windows-x64 --config Release --target fw_effects_bench` and `.private/windows-x64/Release/fw_effects_bench.exe` to time the synthetic mixer. Compare percentiles and checksums on the same machine. The benchmark excludes driver and endpoint latency.

Use `fw_effects_bench.exe --space` for dry, zero-wet, single and combined [echo and convolution](node-studio.md#live-echo-and-short-convolution) inserts, including a 17 ms output offset. Use `--alignment` to compare the original inserts with output timing on and off. Both options skip the denoiser stress case. The zero-wet native case explicitly submits the nodes. Studio prunes those operations when compiling a graph. Check dry and zero-wet output checksums, then run `fw_echo_tests` and `fw_short_ir_tests` for the independent impulse and live/preview comparisons.

Build with [the Windows prerequisites](desktop.md#build-and-launch). These commands never enumerate or open audio devices.

```powershell
.\scripts\build-desktop.ps1 -SelfTest
.\.private\windows-x64\Release\fw_mixer_tests.exe --extended
```

CTest exercises stereo mixing, filters, mute, limiter, stream lifecycle, native message validation and the read-only observer against a synthetic loopback peer. The [Windows shortcut tests](../tests/desktop/hotkey_tests.cpp) simulate registration, conflicts, stale events and cleanup. The hidden app test opens a separate profile and verifies meters, mute, the graph and shutdown. Its native bridge blocks device access, external connections and Windows shortcut registration.

The [simulation test](virtual-testing.md) compares bus samples for a game, meeting and interview. On Windows the hidden app opens a second isolated WebView2 controller, picks guest mute, stereo and load, waits for native readings, enters compact mode and mutes the synthetic guest. It then closes the EQ canvas and locates band 3 gain through the saved card in the other WebView. It locks the first pad, opens a second, checks native bounds through compact and expand, saves eight named cards and mutes another synthetic input. Foreground activation stays disabled in the self-test. The headless paired-page test exercises touch sizes, locking, favorites, undo, graph edits and draft recovery. Run `node --test tests/control.test.mjs tests/panel-control.test.mjs tests/panel-layout.test.mjs tests/panel-windows.test.mjs` for request validation, stale bindings, storage, the ten-second synthetic meter budget and the interview matrix.

Run `npm run test:studio -- --devices-only` for the synthetic picker, including keyboard selection, review, stale candidates, cancellation, stop and manual restart. [Live swap UI checks](../tests/desktop/swap_checks.mjs) cover the mixer and graph, retained processing, shortcuts, stale pad and phone edits and reconnect. The [device_swap test](../tests/desktop/swap_tests.cpp) uses a scripted backend to compare independent stereo frames and delayed sends through successful and failed swaps. It checks gate changes during a slow open, replay, stop and owner-thread disposal. It cannot validate real drivers or end-to-end latency. In the native suite, `ducking` compares aligned and unaligned sends with a 553-frame offset, then closes and reopens the key. The private comparison drops all session delay storage. The Windows hidden self-test bypasses the shell tray. Check the taskbar, tray recovery after shell restart, icon failure and explicit exit separately on an isolated desktop.

For a bitwise comparison of two alignment-capable mixer revisions, export the trusted reference source to an empty `.private/parity-reference` folder. Build the current desktop as above. Use the same x64 MSVC toolchain for the [offline fixture](../tests/desktop/output-parity/compare.cpp) and the reference. The fixture checks four outputs with alignment and effects independently enabled or disabled, including hard mute, recovery and a check for unexpected clock resynchronization. Neither build opens a device.

```powershell
cmake -S .private/parity-reference/apps/windows -B .private/parity-reference/build -A x64 -DFW_DESKTOP=OFF
cmake --build .private/parity-reference/build --config Release --target fw_mix --parallel 1
cmake -S tests/desktop/output-parity -B .private/parity-build -A x64 "-DFW_REFERENCE=$PWD/.private/parity-reference"
cmake --build .private/parity-build --config Release --parallel 1
.private/parity-build/Release/fw_output_parity.exe
```

Run `npm run test:studio -- --panel-only` for the [quick panel scenarios](../tests/desktop/panel_checks.mjs). Use `--panel-pair --pair-bench --images` for simultaneous Windows pads, narrow controls, names, sizes and confirmed mute timing on pad 2 in the simulated host. Use `--panel-nodes` for the inspector, stereo, clipping, recording, send status and load subscription. Use `--panel-bench` separately for synthetic click-to-confirmation timing. The suite also checks drag and arrow reordering, layout isolation, narrow horizontal scrolling and locking. Headless window messages simulate pinning and resizing. The Windows placement test checks work-area and DPI calculations without creating a window. Focus, tray restoration, unplugging a second display and actual window stacking still require an isolated desktop.

Use `--panel-fx` to open a six-band EQ from the canvas, search, add two parameter cards, locate across graphs, block pending edits, reorder, bypass, reload, delete and recreate the band, rebind one card, paste a duplicate rack and undo. Use `--panel-hosts` to simulate navigation, meter demand and recovery on Linux and macOS. The bridge test compiles checks of the [shared polling rule](../apps/native/panel_meters.hpp), including foreground deadlines, hidden views, standby and independent companion demand. Native Qt and WKWebView still need separate platform checks.

Run `npm run test:studio -- --studio-tail-only` for the default suite's post-panel tail on its own: meter, programme and audition checks, Linux and macOS host wording, Linux shortcuts, Voicemeeter imports, channel strips and the closing exercise. Every tail stage opens a fresh synthetic page or its own host context, so this segment is independent of the earlier stages, and the default run still executes all stages in the same order. The runner prints START before each stage and PASS only after it resolves; the tail-only run ends with its own segment summary. A stage without a PASS line marks where a run stopped: a strict outer wall-clock timeout that kills the runner prints no assertion error and is a timeout, not a test failure.

The optional extended test advances 4,492,800,000 synthetic frames at 48 kHz, with two clocks at ±200 ppm. It crosses the 32-bit boundary and requires zero drift resyncs. This simulates 26 hours of clock arithmetic. Actual sustained playback and device reliability require a separate test.

The host-consent decision mapping is exercised by the portable
`host-consent` CTest target (`fw::mapHostConsent`); the
Windows foreground-consent candidate is source-only and
unlinked, and no platform prompt is verified here. See
[native-consent-seam.md](native-consent-seam.md) for the
platform blockers and the real-host test plan, which needs
the Windows, Qt or Xcode toolchain and is not part of the
portable run below.

On Linux or macOS, the [portable core](../apps/native/) can be tested independently. This covers mixing, effects, the session with a scripted backend, the silent test, the recorder with memory sinks and renderer message validation.

```sh
cmake -S apps/native -B .private/portable -DCMAKE_BUILD_TYPE=Release
cmake --build .private/portable
ctest --test-dir .private/portable --output-on-failure
```

### Linux checks

Install [the Linux prerequisites](linux.md#build). Add `-DFW_DESKTOP=OFF` to build only the audio part, without Qt.

```sh
cmake -S apps/linux -B .private/linux -DCMAKE_BUILD_TYPE=Release
cmake --build .private/linux
ctest --test-dir .private/linux --output-on-failure
```

The [launcher](../tests/linux/pipewire.mjs) starts separate servers in temporary folders with virtual sinks and no hardware access. The window test gets a private D-Bus daemon with a simulated shortcut portal, and the other tests get no bus. The test executable refuses to run without it. The checks compare a synthetic microphone and program with independent recordings of each sink. They cover gaps, separation, device loss, repeated runs and a stop while opening, with cycles from 128 to 2048 frames and a 44.1 kHz server. They do not cover real devices, Bluetooth or an actual suspend.

### macOS checks

You need the Xcode command line tools, CMake 3.24 and Node 24. Add `-DFW_DESKTOP=OFF` to build only the audio part, without Node.

```sh
cmake -S apps/macos -B .private/macos -DCMAKE_BUILD_TYPE=Release
cmake --build .private/macos
ctest --test-dir .private/macos --output-on-failure
```

The [tests](../tests/macos/coreaudio_tests.cpp) use simulated devices and do not link the code that reaches real ones. Most run on simulated time. They cover rates from 16 to 192 kHz, clock drift, channel layouts, mute, a late worker, simulated sleep, stalled devices, format changes, device loss, repeated runs, a pending or refused microphone permission and a stop while opening.

The [window tests](../tests/macos/desktop_tests.mm) drive the real interface, menus, shortcut handling and recorder files with simulated devices and a simulated key registry. The application's `--self-test` uses synthetic sources and refuses device access. Both windows stay transparent and need a logged-in desktop session. These tests do not cover real devices, permission prompts, the save dialog, the visible menu bar icon, real global key presses or an actual sleep.

Only with explicit permission, build the target `fw_silent_check` and run it with `--check-silent-process`. [This opt-in program](../tests/macos/silent_check.cpp) is excluded from default builds and CTest. It starts a child that plays silence, records only that child and sends zeros to the default output. macOS may ask for permission to record system audio. The check proves that frames flow both ways through Core Audio. It cannot show audible routing, microphone input, Bluetooth, sleep or latency.

### Linux packages

Commit the change, then run `node scripts/package-linux.mjs` with Podman. It builds the deb, rpm and AppImage from the commit without network access, installs each in clean containers and runs `faderweave --self-test` as an ordinary user. The [script](../scripts/package-linux.mjs) lists the systems. CI builds only a deb.

Containers have no desktop. Before a release, also open each package in a virtual machine or on a computer with GNOME and one with KDE. Check the launcher entry, a native Wayland window, the recording dialog, the tray and a system shortcut.

The window tests run offscreen. One repeats the hidden self-test with synthetic sound. The other uses the real window with the private servers to assign devices, mix, mute from the control pad and stop with F8. It also covers shortcut approval, refusal, late changes, repeated keys, a lost portal and release on stop. It checks saved scenes, refused addresses and recording files in a temporary folder. The save dialog, tray icon, real key presses and a real desktop session need a manual check.

### Effect graphs and recorder

Run `node tests/desktop/browser.mjs --effects-only` for both the editor and a synthetic recorder lifecycle. Use `--record-only` for the transport alone. The optional `--effects-previews` and `--record-previews` flags regenerate the respective bilingual images from synthetic inputs. The native recorder tests use memory sinks, simulated faults, stale block tickets and the device-free session. They must never open a save dialog or select a real endpoint.

### Phone control

Use Node 24 and npm ci --ignore-scripts. Run these checks with synthetic sources only.

- Run node --test tests/remote.test.mjs tests/remote-contract.test.mjs for the service on loopback and the OpenAPI contract.
- Run npm run test:phone and npm run test:studio for the two ends of pairing. The phone simulator uses an in-memory stream and a synthetic catalog. Add --previews to node tests/remote-phone.mjs only to intentionally regenerate both public screenshots.
- On Windows after the desktop build, run npm run test:remote-host with OpenSSL 3 on PATH. The hidden probe starts a disposable WebView2 profile, 5 × 4 rehearsal and ephemeral loopback HTTPS server. A headless mobile viewport trusts just this test public key for its temporary process. Try FW_BROWSER=msedge for Edge. No system certificate store, LAN, devices, foreground apps or registered hotkeys are needed.
- With Python, Pillow and zxing-cpp available, run node tests/remote-host.mjs --decode to verify the QR pixels independently in memory. Set FW_TEST_PACKAGE to the extracted desktop folder name under dist/desktop to exercise the packaged host, service and phone. Keep real-device and external-interface checks separate.

### Preset compatibility checks

Run `node --test tests/preset-xml.test.mjs tests/macros.test.mjs tests/studio.test.mjs` and `npm run test:studio`. For [import changes](desktop.md#import-voicemeeter-xml), use synthetic XML strings and a synthetic catalog. Keep personal exports out of fixtures, issue reports and screenshots.

- Preview an 8 × 8 mixer with different strip and layer levels. Cancel and verify the original draft. Apply and check the resulting send trim and stopped transport.
- Check an opposite mute pair after a manual change. Reject a mixed or unsupported action without a partial edit. Check that a conflicting shortcut still leaves a clickable button. Leave F8 available to stop.
- In **Silent test**, change a send and close the test. Confirm that the draft returns unchanged. Use the simulated catalog to check duplicate device names, first assignment and replacement of an already bound endpoint.

### Offline Windows pad geometry

Use the Visual Studio x64 toolchain and CMake from the repository root. Building only this target with the desktop host disabled needs no WebView2 package. The [test](../tests/desktop/pad_placement_tests.cpp) creates no windows and never enumerates displays. It supplies synthetic work areas and independently rounded frame insets at 96, 120, 144, 168 and 192 DPI. It checks all 25 pairs, negative origins, both pad sizes, edge attachment, a smaller work area, unavailable metrics and an unchanged second window.

Two regressions have explicit expected coordinates. For 120 → 168 DPI, scaling only the outer frame placed the client top at −1011 instead of −1010 and added a pixel to its height. For 192 → 96 DPI, saving the clipped intermediate frame moved the final left edge to 664 instead of 512. Replay both the display change and the later DPI update from the original placement.

```powershell
cmake -S apps/windows -B .private/geometry -A x64 -DFW_DESKTOP=OFF
cmake --build .private/geometry --config Release --target fw_pad_placement_tests --parallel 1
ctest --test-dir .private/geometry -C Release -j 1 --timeout 10 -R '^pad_placement$' -V
node --test --test-concurrency=1 tests/control.test.mjs tests/panel-control.test.mjs tests/panel-layout.test.mjs tests/panel-windows.test.mjs
```

Use an isolated Windows desktop to verify actual frame metrics, message order during unplug and reconnect, focus, z-order and tray recovery.

### Windows session cost

Use the [synthetic session benchmark](session-cost.md) · [中文步骤](session-cost.zh-CN.md) to compare visible, hidden and restored polling with and without live device replacement. It uses an in-memory backend, has no device or sound output and is excluded from normal builds. Reserve long runs and interference tests for a separate, idle test machine.

Use the [application return fixture](../tests/desktop/return_tests.cpp) to reproduce a full queue wrap during a confirmed output change, rapid mute and reopen, and output alignment. No running application is captured. To verify blocked candidate cancellation and the last completed swap at stop, run the [scripted exchange tests](../tests/desktop/swap_tests.cpp).

### Optional mixer benchmark

The [synthetic mixer benchmark](../tests/desktop/mixer_bench.cpp) is excluded from default builds and CTest. After configuring the Windows build above, run these commands from the repository root with CMake on PATH.

```powershell
cmake --build .private/windows-x64 --config Release --target fw_mixer_bench
.\.private\windows-x64\Release\fw_mixer_bench.exe
```

The benchmark warms up the mixer with generated stereo samples. It times repeated blocks with muted, sparse and full routing, then exercises signal processing and simulated clock drift. It checks sample and meter checksums across repetitions and flags unexpected resynchronization. Compare median time per block and output throughput on the same hardware with the same build settings. The benchmark excludes WebView2, WASAPI and real devices. It cannot measure desktop power use, end-to-end latency or call quality.

### Optional silent endpoint check

Only with explicit permission on a Windows 11 test system, build target `fw_silent_check` in Release and run it with `--check-silent-process`. [This opt-in program](../tests/desktop/silent_check.cpp) is excluded from default builds, CTest and the application. It starts a child rendering silence, captures only that process tree and sends zeros to the default multimedia playback endpoint. It never requests the microphone or whole-device loopback. The send stays at zero. It requires at least one second of frames on both sides, exactly zero output and an input residual below two PCM16 steps. It cannot establish audible routing, isolation between active sound sources or call quality.

## What to expect

1. Choose **Share music**. With solo off, mute the microphone and check **V1**. Music stays open, and the mic path becomes dashed. The input meter may still move.
2. Select **Solo + mute**. The warning explains why the microphone can be open. In **Voice chat**, enable **Call return → V1** in the matrix and check the echo warning.
3. Use the [native fixture](../tests/native/README.md) to rename and move a voice source, then recall the stored scene. The selection stays on the moved source. The send returns to its old slot. The review banner identifies V1 and the MCP result contains `feedsChanged`.
4. Stop the peer. Live strips, old meters and the matrix disappear. Live inspection fails until a new valid snapshot arrives. On reconnect, the observer requires a new selection.

## Hardware checklist

**Still pending.** Synthetic and silent tests do not establish actual endpoint identity, audible latency, driver reliability or privacy on a physical system.

Use a disposable session and a private receiving endpoint with test signals. Avoid active calls. Save the starting configuration and restore it after testing.

- [ ] Confirm the hardware monitor, virtual capture endpoint and receiving application independently. Record version, sample rate and buffer size without device names.
- [ ] Send two distinguishable test signals. Mute one strip, keep music enabled and check both outputs at the receiving end. Repeat with solo, a muted bus and a post-fader effect tail.
- [ ] Rename a strip, reorder it, recall a scene, then duplicate a source description. Check the actual destination and the observer's selected strip after each step.
- [ ] Unplug and reconnect a test device, switch sample rates, suspend and resume. Verify the status, missing-meter behavior and fresh selection after a reconnect.
- [ ] Run an extended session while observing CPU, memory, dropouts and reconnects. Share aggregate results only.

## Before publishing

Review `git diff --cached --stat` and `git diff --cached --check`, then run `node scripts/check.mjs --staged`. It reads the Git index, checks license text and SPDX markers, rejects unwanted file types and scans common private-data patterns and PNG metadata. Manually inspect the staged paths, images and any archives too. The scanner cannot recognize every secret.
