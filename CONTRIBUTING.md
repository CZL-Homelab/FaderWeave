# Contributing to FaderWeave

Issues and pull requests in English or Chinese are welcome. 欢迎用中文或英文说明问题、复现步骤和预期行为。

## Start with a reproducible case

Use the built-in demo or add a synthetic fixture to [tests](tests/). Include the OS, Node and browser versions, the view and the steps to reproduce. For real audio issues, describe the signal path using generic labels like **input 2 → V1**. Keep access codes, local URLs, real device and app names, profile exports and recordings out of public reports.

## Make a change

- Run `node start.mjs` to work on the console. No dependency installation is needed for the app.
- Put shared signal rules in [packages/routes](packages/routes/). Test the mixer, graph, matrix and inspector against the same case. Keep browser strings in both languages in [i18n.mjs](apps/console/i18n.mjs).
- Live mode has no mixer write path. Use simulated data to prototype editing. Keep the current upstream message allowlist covered by tests.
- Run the [verification steps](docs/verification.md) and include the relevant results and outstanding hardware checks in the pull request.
- Review every file you stage, then run `node scripts/check.mjs --staged`. Use the synthetic browser previews for public screenshots.

## Preserve attribution

New original contributions use [AGPL-3.0-only](LICENSE). The three adapted files under [third_party/audiorouter](third_party/audiorouter/) retain [GPL-3.0-only](LICENSES/GPL-3.0-only.txt). Preserve notices and record the modification date. For new third-party material, include the source path, exact revision, authors, terms and changes in [the notices](THIRD_PARTY_NOTICES.md) and update [the manifest](third_party/upstreams.json).
