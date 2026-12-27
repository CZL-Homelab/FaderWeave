# Working on FaderWeave

This guide applies to the whole repository. Start with [the project overview](README.md) and [the architecture](docs/architecture.md). Preserve work already in the checkout. Keep each change focused and describe what you verified.

## Find the right layer

| Change | Start here | Check |
| --- | --- | --- |
| Signal gates, source identity, scene comparisons | [packages/routes](packages/routes/) | `node --test tests/routes.test.mjs tests/hydra.test.mjs` |
| Hydra authentication, snapshots, deltas, meter frames | [adapters/hydra](adapters/hydra/) | `node --test tests/hydra.test.mjs` |
| Mixer, inspector, matrix, graph, translations | [apps/console](apps/console/) | `npm run test:browser` |
| Local server and read-only MCP | [services](services/) | `node --test tests/service.test.mjs tests/inspection.test.mjs` |
| Launchers and packaging | [scripts](scripts/) and [start.mjs](start.mjs) | `npm run build:demo` and the [release checklist](docs/releasing.md) |

## Protect the live session

- Use synthetic data by default. Never open an existing audio session, capture real audio, install a driver or change a user's device settings as part of a routine test.
- Live mode sends only `hello` and a meter subscription. Keep it one-way. The demo is the place to try edits. A slot number or a display name cannot authorize changes.
- Keep the browser service on IPv4 loopback. The optional MCP reader uses local IPC. Preserve separate capabilities and the field allowlist. Never print or commit codes, launch links, raw frames, private source labels or session files.
- A stale or broken connection must clear live state. Never substitute synthetic readings for missing data. Keep the distinction between a configured route and verified sound at the receiving end.
- Keep the runtime free of npm dependencies. Preserve the standalone demo's offline operation. Change shared signal behavior in one place and check both views.
- Keep English and Simplified Chinese strings aligned. Preserve keyboard controls and reduced motion. Use `node tests/browser.mjs --previews` only for intentional changes to synthetic screenshots.

## Before handing off

1. Use Node 24 for routine development. Run `npm run check` from a Git checkout. Use `npm ci --ignore-scripts` before browser tests. No install is needed to run the app.
2. Run the relevant tests above. On Windows, follow [the optional native probe](tests/native/README.md) for protocol or DSP assumptions. Use only its disposable export. State any hardware or browser coverage gaps.
3. Keep original modules under AGPL-3.0-only. Preserve GPL-3.0-only notices in the three [AudioRouter adaptations](third_party/audiorouter/). Record new upstream revisions and dated changes in [the notices](THIRD_PARTY_NOTICES.md).
4. Check the diff and stage only intended files. Run `git diff --cached --check` and `node scripts/check.mjs --staged`. Exclude `.private/`, `dist/`, dependencies, binaries and recordings.
5. Use a topic branch and pull request for `main`. Keep workflows read-only and pin actions to full commits. Leave publication, repository settings and version tags to an explicitly authorized release or maintenance task.
