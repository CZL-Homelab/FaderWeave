# Contributing to FaderWeave

Thanks for helping improve the mixer and graph. English and Chinese are welcome. 欢迎用中文描述使用场景、复现步骤、测试结果和改进建议。

Read the [code of conduct](CODE_OF_CONDUCT.md). Use [Discussions](https://github.com/CZL-Homelab/FaderWeave/discussions) for questions and open-ended designs. For a reproducible defect, concrete feature request or hardware result, [choose an issue form](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose). Report vulnerabilities through [the private channel](SECURITY.md).

## Run a checkout

Fork the project on GitHub and clone your fork. Use Node 24 and a current Chrome or Edge. The application has no npm runtime dependencies.

```sh
git switch -c fix/short-description
node start.mjs
```

Open the local link printed by the terminal. The demo needs no audio hardware. Try **Share music**, mute the microphone and compare V1 in the mixer, routing graph and matrix. Use **Ctrl+C** to stop the service.

For [Windows Studio](docs/desktop.md), run `.\scripts\build-desktop.ps1 -SelfTest` on Windows. Use **Silent test** to try the native mixer without opening devices. Test real endpoints only with explicit permission in a disposable setup.

## Make one verifiable change

- Follow the [engineering principles](docs/principles.md) · [开发宗旨](docs/principles.zh-CN.md). Describe the user benefit and how to undo the change. When runtime cost changes, compare the affected states with a baseline, including the feature switched off. Explain resource limits, cleanup, failure behavior and any gaps in measurement.
- For signal behavior, add a synthetic case to [tests](tests/) and put the shared rule in [packages/routes](packages/routes/). Preserve source tracking and clear stale data after a disconnect.
- For UI work, update [both languages](apps/console/i18n.mjs), check narrow and desktop widths, keyboard use and reduced motion. Generate public screenshots from the demo only.
- Keep Hydra access read-only and bound to loopback. Keep Studio's device selection and start review explicit. Do not add arbitrary host selection, permanent tokens, telemetry or recorded user sessions.
- Include version and platform information when reporting compatibility. Replace private names with generic slot labels. Omit recordings, profile exports, real launch URLs, access codes and raw frames.

## Test and submit

```sh
npm run check
npm ci --ignore-scripts
npm run test:browser
npm run test:studio
```

The first command runs source checks and Node tests. The other commands prepare and run headless browser tests. See [verification](docs/verification.md) for Edge, synthetic previews, optional native tests and hardware coverage. Consult [AGENTS.md](AGENTS.md) for the code map.

Stage the intended files and review them before committing.

```sh
git diff --cached --stat
git diff --cached --check
node scripts/check.mjs --staged
```

Open a pull request against `main`. Explain what changed, how to reproduce it, tests run and any remaining gaps. Link a relevant issue if one exists. External workflow runs need maintainer approval. Keep the branch up to date, resolve review threads and wait for the required checks. Maintainers can squash or rebase the change.

## Preserve attribution

New original contributions use [AGPL-3.0-only](LICENSE). The three adapted files under [third_party/audiorouter](third_party/audiorouter/) retain [GPL-3.0-only](LICENSES/GPL-3.0-only.txt). Preserve notices and record modification dates. For new third-party material, provide the source path, exact revision, authors, terms and changes in [the notices](THIRD_PARTY_NOTICES.md) and update [the manifest](third_party/upstreams.json). Include only material you have the right to contribute.
