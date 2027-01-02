# Working on FaderWeave

This guide applies to the whole repository. Start with [the project overview](README.md) and [the architecture](docs/architecture.md). Preserve work already in the checkout. Keep each change focused and describe what you verified.

## Register and triage issues

Follow the [issue registration and label guide](docs/feedback-register.md) for every new issue, including CLI and API submissions. Check open and closed reports before allocating an ID. Verify the remote title, ID, type, areas, relevant topics, one priority and one intake state. Preserve existing valid labels. Only mark work queued or high priority on a maintainer decision. Keep vulnerability details [private](SECURITY.md).

## Design for continuous use

Follow the [engineering principles](docs/principles.md) · [性能优先，优化到家，稳定不炸，功能全面](docs/principles.zh-CN.md).

- Keep the audio path bounded. Preserve mute, routing and stop under load. Let hidden views stop painting without silencing a running mix.
- Give each new worker, queue, timer or subscription an owner, a limit and a cleanup path. Reuse shared rules. Remove obsolete paths when replacing them.
- For changes that affect runtime cost, compare the relevant foreground and background scenarios with a baseline. Check the disabled path and recovery. Report unmeasured cases. Keep stress and endurance tests off active user sessions.

## Find the right layer

| Change | Start here | Check |
| --- | --- | --- |
| Signal gates, source identity, scene comparisons | [packages/routes](packages/routes/) | `node --test tests/routes.test.mjs tests/hydra.test.mjs` |
| Hydra authentication, snapshots, deltas, meter frames | [adapters/hydra](adapters/hydra/) | `node --test tests/hydra.test.mjs` |
| Mixer, inspector, matrix, graph, translations | [apps/console](apps/console/) | `npm run test:browser` |
| Effect graphs and recording | [Compiler](packages/routes/workflow.mjs), [canvas](apps/studio/workflow.mjs), [engine](apps/native/audio/effects.cpp) | node --test tests/workflow.test.mjs, npm run test:studio and native synthetic checks |
| Desktop devices, scenes, graph patching and review | [apps/studio](apps/studio/) and [studio.mjs](packages/routes/studio.mjs) | `npm run test:studio` and `node --test tests/studio.test.mjs` |
| Host features and platform wording | [host.mjs](apps/studio/host.mjs) and [messages](apps/studio/messages.mjs) | `npm run test:studio` |
| Interview and local control pad | [Interview template](apps/studio/interview.mjs), [control messages](apps/studio/control.mjs), [pad](apps/windows/pad.cpp) | `node --test tests/control.test.mjs`, `npm run test:studio` and [virtual routing tests](docs/virtual-testing.md) |
| Voicemeeter XML preview, mapping and local buttons | [Import dialog](apps/studio/import.mjs), [decoder](apps/studio/voicemeeter.mjs) and [macros](apps/studio/macros.mjs) | `node --test tests/macros.test.mjs tests/studio.test.mjs` and `npm run test:studio` |
| Windows global shortcuts and tray | [Shortcut state](apps/studio/shortcuts.mjs), [registrations](apps/windows/hotkeys.cpp), [bridge](apps/windows/bridge.cpp) and [tray](apps/windows/tray.cpp) | `node --test tests/macros.test.mjs`, `npm run test:studio` and [device-free desktop checks](docs/verification.md#desktop-checks) |
| Portable mixer, session, recorder and bridge | [apps/native](apps/native/) without operating system headers. Platforms implement [Backend](apps/native/audio/backend.hpp) and extend [StudioBridge](apps/native/studio_bridge.hpp) | [Portable core tests](docs/verification.md#desktop-checks) |
| Linux window and PipeWire | [Qt host](apps/linux/desktop/) and [backend](apps/linux/audio/) | [Private PipeWire server](docs/verification.md#linux-checks). Never run a test executable against a real session |
| Linux packages | [Metadata](apps/linux/package.cmake), [build environments](apps/linux/package/) and [script](scripts/package-linux.mjs) | [Package self-tests in containers](docs/verification.md#linux-packages) |
| macOS window | [AppKit host](apps/macos/desktop/) with WebKit | [Simulated devices and keys](docs/verification.md#macos-checks), `npm run test:studio` |
| macOS audio | [Core Audio backend](apps/macos/audio/). Only [hal.mm](apps/macos/audio/hal.mm) reaches real devices | [Simulated devices](docs/verification.md#macos-checks). Never link hal.mm into a routine test |
| Windows host and WASAPI | [apps/windows](apps/windows/) | [Device-free desktop checks](docs/verification.md#desktop-checks) |
| Optional phone control | [Desktop approval](apps/studio/remote.mjs), [client](apps/remote/) and [v1 protocol](docs/control-api.md) | npm run test:phone and the [isolated checks](docs/verification.md#phone-control) |
| Local server and read-only MCP | [services](services/) | `node --test tests/service.test.mjs tests/inspection.test.mjs` |
| Launchers and packaging | [scripts](scripts/) and [start.mjs](start.mjs) | `npm run build:demo` and the [release checklist](docs/releasing.md) |

## Protect the live session

- Use synthetic data by default. Never open an existing audio session, capture real audio, install a driver or change a user's device settings as part of a routine test.
- Both Hydra observers send only `hello` and a meter subscription. Keep them one-way. A slot number or a display name cannot authorize changes.
- Keep Studio stopped at launch, after scene recall and after import. Require reviewed assignments before opening devices. Preserve sends on first assignment to an imported slot. Rebinding clears affected routes and buttons. Use only in-memory probes for routine testing. Keep manual endpoint checks out of CI.
- Treat XML and macro requests as untrusted data. Use synthetic strings for fixtures. Never publish presets, device names or personal shortcut maps. Limit actions to supported Studio controls. Skip an unsupported button as a unit and never execute initialization requests.
- Keep shortcuts window-only by default. Register only explicitly enabled, fully assigned buttons during a running mix or silent test. Release registrations on stop. Keep bare F8 local. Use simulated registrations in routine tests. The tray can toggle only one unambiguous Studio input mute.
- The optional phone companion is separate. Test it only on IPv4 loopback with synthetic data. Require explicit desktop opt-in and trusted HTTPS for a selected private adapter. Never expose the observer, raw frames, device IDs, keys, shortcuts, tokens or unrestricted commands. Keep OpenAPI and both client checks aligned.
- Keep the browser observer service on IPv4 loopback. The optional MCP reader uses local IPC. Preserve separate capabilities and the field allowlist. Never print or commit codes, launch links, raw frames, private source labels or session files.
- Keep the control pad inside the local desktop host. It can only adjust mute and gain on assigned channels in the current run. Keep device selection, routing and start in Studio. Rehearsals must restore the previous draft and omit personal shortcuts.
- A stale or broken connection must clear live state. Never substitute synthetic readings for missing data. Keep the distinction between a configured route and verified sound at the receiving end.
- Keep graph nodes and parameter ranges allowlisted. Reject feedback before applying changes. Keep annotations out of DSP and remote messages. Preserve hard mutes across sends and time-based effects. Test recording only with synthetic data and disposable destinations.
- Record one post-limiter bus at a time. Only local foreground approval can create a new WAV. Keep paths and transport state out of scenes. Do not add recording commands to remote or macro controls.
- Keep the runtime free of npm dependencies. Preserve the standalone demo's offline operation. Change shared signal behavior in one place and check both views.
- Keep English and Simplified Chinese strings aligned. Preserve keyboard controls and reduced motion. Use the [synthetic preview commands](docs/verification.md#run-locally) only for intentional changes to screenshots.

## Before handing off

1. Use Node 24 for routine development. Run `npm run check` from a Git checkout. Use `npm ci --ignore-scripts` before browser tests. Follow [the desktop build guide](docs/desktop.md) for Windows prerequisites.
2. Run the relevant tests above. On Windows, follow [the optional native probe](tests/native/README.md) for protocol or DSP assumptions. Use only its disposable export. State any hardware or browser coverage gaps.
3. Keep original modules under AGPL-3.0-only. Preserve GPL-3.0-only notices in the three [AudioRouter adaptations](third_party/audiorouter/). Record new upstream revisions and dated changes in [the notices](THIRD_PARTY_NOTICES.md).
4. Check the diff and stage only intended files. Run `git diff --cached --check` and `node scripts/check.mjs --staged`. Exclude `.private/`, `dist/`, dependencies, binaries and recordings.
5. Branch from `origin/develop` and target `develop` with topic PRs. Promote only the tested same-repository `develop` tip to `main` by merge commit. Follow [the parallel workflow](CONTRIBUTING.md) for handoffs and base synchronization. Keep workflows read-only and pin actions to full commits. Leave publication, repository settings and version tags to an explicitly authorized release or maintenance task.
