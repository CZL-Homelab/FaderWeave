# Upstream references and notices

FaderWeave is independently maintained. The repository includes three adapted AudioRouter modules, two unmodified GNU license texts and the WebView2 SDK notice. The [revision manifest](third_party/upstreams.json) lists the upstream commits, source blob IDs and SDK digest. No upstream application, driver, audio asset, model or logo is distributed here.

## Microsoft Edge WebView2

The Windows build uses [Microsoft.Web.WebView2 1.0.4443.33](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.4443.33) from Microsoft Corporation. On 2026-12-27 the project added build-time extraction of `build/native/include/WebView2.h` and `build/native/x64/WebView2LoaderStatic.lib` without modification. The loader links into the desktop executable. See the unmodified [BSD-3-Clause notice](LICENSES/WebView2.txt) from the package's `LICENSE.txt`. The WebView2 Runtime is installed separately and is excluded from the package.

## Hydra Mixer

- [TicT4x/Hydra-Mixer](https://github.com/TicT4x/Hydra-Mixer/tree/8e4438a8e7773477827421d7fd02f50e1510835e) · v0.8.8
- Copyright (C) 2026 Til. [Original notice](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/README.md#license)
- [Upstream GNU AGPL v3](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/LICENSE) · [Local text](LICENSE)
- The upstream [VAC API notice](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/external/vacapi/README.txt#L1-L7) calls for clarification of redistribution rights. This project does not include that header.

Hydra runs independently. FaderWeave implements a client of its Remote protocol. The [native test harness](tests/native/) operates on a separately obtained, disposable Hydra source export. The harness changes the test target, storage location and device setup and grants a test fixture access to the DSP functions. The production adapter does not require a patched Hydra. No local test export or build product is part of the distribution.

## AudioRouter

- [MrDesjardins/audiorouter](https://github.com/MrDesjardins/audiorouter/tree/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410) · main at review time
- Copyright (C) 2026 Patrick Desjardins. [Original notice](https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/README.md#license)
- [Upstream GNU GPL v3 only](https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/Cargo.toml#L6-L9) · [Local text](LICENSES/GPL-3.0-only.txt)
- The upstream virtual audio driver includes [separate license terms](https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/drivers/audiorouter-virtual/LICENSE-MS-PL.txt). No driver is bundled here.

### Included adaptations

Modified on 2026-12-27 by FaderWeave contributors. These files and their copies in the offline demo and desktop app retain **GPL-3.0-only**. The original functions were written in TypeScript. We removed type annotations and application imports to use the algorithms in a browser without a build step.

| Upstream file at the pinned revision | Local file | Changes |
| --- | --- | --- |
| [ui/src/smartLayout.ts](https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/ui/src/smartLayout.ts) | [layout.mjs](third_party/audiorouter/layout.mjs) | Adapted source classification for Hydra input strips and reduced spacing between rows and components. |
| [ui/src/graphView.ts](https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/ui/src/graphView.ts) | [related.mjs](third_party/audiorouter/related.mjs) | Extracted the enabled-component traversal used for selection highlighting. |
| [ui/src/flowLine.tsx](https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/ui/src/flowLine.tsx) | [motion.mjs](third_party/audiorouter/motion.mjs) | Extracted Bézier length estimation, path samples and constant-speed motion keyframes. Omitted the React components. |

AudioRouter's engine, drivers, user interface assets, translations and MCP implementation are not bundled. We wrote the FaderWeave interface, protocol observer and stdio tools for this project.

## Development dependencies

[Playwright Core](https://github.com/microsoft/playwright) is used only for isolated UI tests. Its npm package is locked in [package-lock.json](package-lock.json) and carries its own Apache-2.0 license. Optional interoperability tests use the separately installed [MCP TypeScript SDK](https://github.com/modelcontextprotocol/typescript-sdk). Neither dependency is included in the application or the offline demo.

## Community documents

The [code of conduct](CODE_OF_CONDUCT.md) uses the [Contributor Covenant 2.0](https://www.contributor-covenant.org/version/2/0/code_of_conduct/) by Coraline Ada Ehmke and contributors, licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). FaderWeave contributors supplied reporting instructions and the license note.

## Future imports and distribution

For each import, record the source repository, exact revision, upstream and destination paths, applicable license, copyright holders and dated changes. Preserve original notices and mark modified files. Review nested dependencies and assets separately.

Section 13 of the [AGPL v3](LICENSE) and [GPL v3](LICENSES/GPL-3.0-only.txt) permits combining works under these licenses. Each part retains its applicable terms. The AGPL network-interaction requirements apply to the combination as described in GPL v3 section 13. For applicable releases, provide the corresponding source, including the required build and installation scripts. Where applicable, prominently offer remote users free access to the source matching the running version.
