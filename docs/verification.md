# Verification guide

[Home](../README.md) · [中文首页](../README.zh-CN.md) · [Native probe](../tests/native/README.md)

The test layers below use synthetic data. No microphone, audio driver, conferencing account or existing Hydra profile is needed. Use a clean Git checkout for the publication check. For a ZIP without Git metadata, run `npm test` instead of `npm run check`.

## Run locally

```sh
npm run check
npm ci --ignore-scripts --no-audit --no-fund
npm run test:browser
node scripts/build-demo.mjs
```

The console uses only Node built-ins. Browser tests use the pinned `playwright-core` package and a locally installed Chrome. In PowerShell, set `$env:FW_BROWSER = 'msedge'` to use Edge instead. The tests use an isolated headless browser. They block requests outside the two test origins and the generated demo file.

| Test | What it checks |
| --- | --- |
| [Routes](../tests/routes.test.mjs) | Signal gates, fader math, independent music, echo example, unique-source selection, graph traversal, geometry and dense layouts. |
| [Hydra transport](../tests/hydra.test.mjs) | Sparse and reordered slots, atomic deltas, authentication failures, timeouts, reconnects, stale frames, interleaved route and layout changes and outbound message types. |
| [Loopback service](../tests/service.test.mjs) | Static allowlist, request boundaries, launch keys, late readers and cleanup. |
| [MCP](../tests/inspection.test.mjs) | Initialization, real stdio framing, tool arguments, opt-in live reader, separate keys and redacted responses. |
| [Browser](../tests/browser.mjs) | Fader and keyboard edits, scenes, graph movement, matrix, bilingual UI, read-only controls, inert names, loss of signal, 256 sends and the offline HTML. |
| [Optional native Windows tests](../tests/native/README.md) | Actual upstream DSP and Remote server in a test build, compared with the observer, browser and official MCP client. |

The browser suite covers both views at 320, 390, 768, 1024, 1280 and 1440 pixels wide and checks reduced motion. To regenerate the four README images from the demo only, run `node tests/browser.mjs --previews`. Inspect them before committing.

## What to expect

1. Choose **Share music**. With solo off, mute the microphone and check **V1**. Music stays open, and the mic path becomes dashed. The input meter may still move.
2. Select **Solo + mute**. The warning explains why the microphone can be open. In **Voice chat**, enable **Call return → V1** in the matrix and check the echo warning.
3. Use the [native fixture](../tests/native/README.md) to rename and move a voice source, then recall the stored scene. The selection stays on the moved source. The send returns to its old slot. The review banner identifies V1 and the MCP result contains `feedsChanged`.
4. Stop the peer. Live strips, old meters and the matrix disappear. Live inspection fails until a new valid snapshot arrives. On reconnect, the observer requires a new selection.

## Hardware checklist

**Pending for 0.1.0.** The synthetic tests exercise processing and protocol behavior. They do not establish actual endpoint identity, audible latency, driver reliability or privacy on a physical system.

Use a disposable session and a private receiving endpoint with test signals. Avoid active calls. Save the starting configuration and restore it after testing.

- [ ] Confirm the hardware monitor, virtual capture endpoint and receiving application independently. Record version, sample rate and buffer size without device names.
- [ ] Send two distinguishable test signals. Mute one strip, keep music enabled and check both outputs at the receiving end. Repeat with solo, a muted bus and a post-fader effect tail.
- [ ] Rename a strip, reorder it, recall a scene, then duplicate a source description. Check the actual destination and the observer's selected strip after each step.
- [ ] Unplug and reconnect a test device, switch sample rates, suspend and resume. Verify the status, missing-meter behavior and fresh selection after a reconnect.
- [ ] Run an extended session while observing CPU, memory, dropouts and reconnects. Share aggregate results only.

## Before publishing

Review `git diff --cached --stat` and `git diff --cached --check`, then run `node scripts/check.mjs --staged`. It reads the Git index, checks license text and SPDX markers, rejects unwanted file types and scans common private-data patterns and PNG metadata. Manually inspect the staged paths, images and any archives too. The scanner cannot recognize every secret.
