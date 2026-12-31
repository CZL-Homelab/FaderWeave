# Upstream references and notices

FaderWeave is independently maintained. The repository includes three adapted AudioRouter modules, two unmodified GNU license texts and the WebView2 SDK notice. The [revision manifest](third_party/upstreams.json) lists the upstream commits, source blob IDs and SDK digest. No upstream application, driver, audio asset, model or logo is distributed here.

## Microsoft Edge WebView2

The Windows build uses [Microsoft.Web.WebView2 1.0.4443.33](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.4443.33) from Microsoft Corporation. On 2026-12-27 the project added build-time extraction of `build/native/include/WebView2.h` and `build/native/x64/WebView2LoaderStatic.lib` without modification. The loader links into the desktop executable. See the unmodified [BSD-3-Clause notice](LICENSES/WebView2.txt) from the package's `LICENSE.txt`. The WebView2 Runtime is installed separately and is excluded from the package.

## Qt and PipeWire

The Linux build links dynamically to the installed [Qt 6](https://www.qt.io/) libraries under LGPL-3.0-only, including Qt WebEngine with its bundled Chromium components, and to [PipeWire](https://pipewire.org/) under MIT. On 2026-12-28 the project added this integration. It reads the Qt WebChannel script from the installed library at run time. No Qt, Chromium or PipeWire source or binary is copied into this repository. The deb and rpm packages use the libraries of the distribution.

The optional AppImage includes unmodified shared libraries of the official Qt 6.8.3 build, under LGPL-3.0-only, with the [Chromium components of Qt WebEngine](https://doc.qt.io/qt-6.8/qtwebengine-licensing.html) under their own licenses. The matching source is in the [Qt archive](https://download.qt.io/archive/qt/6.8/6.8.3/). It also includes libraries from Ubuntu 24.04, whose source is in the [Ubuntu archive](https://launchpad.net/ubuntu/noble), and the MIT-licensed [AppImage runtime](https://github.com/AppImage/type2-runtime/tree/20251108). PipeWire comes from the running system. To use a modified library, run the AppImage with `--appimage-extract`, replace the file under `squashfs-root/usr/lib` and start `squashfs-root/AppRun`. The LGPL-3.0 and GPL-3.0 texts are in `usr/share/doc/faderweave`.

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

## QR codes

[Project Nayuki, QR Code generator library](https://github.com/nayuki/QR-Code-generator/blob/720f62bddb7226106071d4728c292cb1df519ceb/typescript-javascript/qrcodegen.ts) v1.8.0, MIT. On 2026-12-28 FaderWeave transformed the TypeScript source with Node 24's TypeScript transform, kept the notice, removed trailing whitespace and exported QrCode as an ES module in [third_party/nayuki/qrcodegen.js](third_party/nayuki/qrcodegen.js). Studio loads this module when displaying an invitation. No online QR service is involved.

```text
QR Code generator library (TypeScript)

Copyright (c) Project Nayuki. (MIT License)
https://www.nayuki.io/page/qr-code-generator-library

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:
- The above copyright notice and this permission notice shall be included in
  all copies or substantial portions of the Software.
- The Software is provided "as is", without warranty of any kind, express or
  implied, including but not limited to the warranties of merchantability,
  fitness for a particular purpose and noninfringement. In no event shall the
  authors or copyright holders be liable for any claim, damages or other
  liability, whether in an action of contract, tort or otherwise, arising from,
  out of or in connection with the Software or the use or other dealings in the
  Software.
```

## ComfyUI graph model

On 2026-12-30 FaderWeave contributors converted four complete modules by ComfyUI_frontend contributors at [f139c90](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/packages/graph-model/src/arrange/arrange.ts) from TypeScript to ES modules with Node 24 `stripTypeScriptTypes` in transform mode. We added attribution headers and explicit `.js` import suffixes in the snap solver. The algorithms are unchanged. The [upstream license](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/LICENSE) is [GPL-3.0-only](LICENSES/GPL-3.0-only.txt). The Studio adapters are separate AGPL-3.0-only modules.

| Upstream | Local copy |
| --- | --- |
| [packages/graph-model/src/arrange/arrange.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/packages/graph-model/src/arrange/arrange.ts) | [arrange.js](third_party/comfyui/arrange.js) |
| [packages/graph-model/src/arrange/cornerResize.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/packages/graph-model/src/arrange/cornerResize.ts) | [cornerResize.js](third_party/comfyui/cornerResize.js) |
| [packages/graph-model/src/arrange/selectionResize.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/packages/graph-model/src/arrange/selectionResize.ts) | [selectionResize.js](third_party/comfyui/selectionResize.js) |
| [packages/graph-model/src/arrange/snapSolver.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/packages/graph-model/src/arrange/snapSolver.ts) | [snapSolver.js](third_party/comfyui/snapSolver.js) |

Also on 2026-12-30 we extracted the timing constants and `calculateEdgePanSpeed` from [useAutoPan.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/renderer/core/canvas/useAutoPan.ts) to [edgePan.js](third_party/comfyui/edgePan.js) under the same license. Studio schedules frames for a captured pointer and uses the viewport's native scroll limits.

On 2026-12-31 FaderWeave contributors extracted the wheel step and scale limits from [useMinimapInteraction.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/renderer/extensions/minimap/composables/useMinimapInteraction.ts) and the offset calculation from [useMinimapViewport.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/renderer/extensions/minimap/composables/useMinimapViewport.ts) into [minimap.js](third_party/comfyui/minimap.js) under GPL-3.0-only. The adapter passes the current camera and viewport dimensions in place of Vue references.

On 2026-12-31 we converted two more complete GPL-3.0-only modules from the same revision with Node 24. [selectionIntent.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/core/selection/selectionIntent.ts) became [selectionIntent.js](third_party/comfyui/selectionIntent.js) and [layoutMath.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/renderer/core/layout/utils/layoutMath.ts) became [layoutMath.js](third_party/comfyui/layoutMath.js). Studio supplies visible items and sampled cable paths to the selection and geometry functions.

## LiteGraph in ComfyUI

On 2026-12-28 FaderWeave contributors adapted computeExecutionOrder and arrange in [LGraph.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/src/LGraph.ts#L978-L1137) from the [MIT-licensed LiteGraph subtree](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/LICENSE) into [order.js](third_party/litegraph/order.js). The adaptation uses validated link lists, rejects cycles, omits annotations and positions fixed-size cards. The DOM renderer and DSP are original code. The [design references](docs/node-studio.md) identify the additional ComfyUI and Voicemeeter material consulted.

On 2026-12-30 FaderWeave contributors adapted the MIT-licensed [rectangle tests in measure.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/measure.ts#L67-L180) and [group membership in LGraphGroup.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphGroup.ts#L422-L470) into [groups.js](third_party/litegraph/groups.js). The TypeScript types were stripped with Node 24. The group routine accepts snapshots of visible items and returns a set. One pass covers a flat canvas with enclosed frames. Audio commands and recording controls stay with Studio. On the same date we extracted the camera methods from [DragAndScale.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/DragAndScale.ts), wheel recognition from [CanvasPointer.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/CanvasPointer.ts) and wheel movement from [LGraphCanvas.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts#L3896-L3943) to [navigation.js](third_party/litegraph/navigation.js). We removed TypeScript types and canvas drawing, supplied the navigation mode as an argument and added cleanup for the wheel timer. On 2026-12-31 we adapted the item and link marquee rules from [LGraphCanvas.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts#L4107-L4226) into [marquee.js](third_party/litegraph/marquee.js) for a flat graph with precomputed membership. We also extracted `_findFreeSlot` from [LGraphNode.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphNode.ts#L2955-L2981) into [slots.js](third_party/litegraph/slots.js), replacing method calls with an occupancy predicate and direct array indexing. The notice below applies to all five LiteGraph adaptations.

On 2026-12-31 FaderWeave contributors also extracted [createBounds](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/measure.ts#L333-L354) and the [immediate and animated framing methods](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/DragAndScale.ts#L206-L391) into [navigation.js](third_party/litegraph/navigation.js) under the same MIT license. Node 24 removed the TypeScript types. The adaptation keeps scale and offset on the camera instance and uses the DOM viewport in CSS pixels. Studio schedules and cancels frames, including when reduced motion is requested.

On 2026-12-31 FaderWeave contributors adapted the ordering rule in [LGraphGroup.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphGroup.ts#L454-L473) and the nested movement set in [utils/collections.ts](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/utils/collections.ts#L19-L62) in [groups.js](third_party/litegraph/groups.js). Studio orders a copy of the visible frames for DOM hit testing and iterates a frozen selection once per drag with a visited set. The same MIT notice applies.

```text
Copyright (C) 2013 by Javi Agenjo

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## Development dependencies

[Playwright Core](https://github.com/microsoft/playwright) is used only for isolated UI tests. Its npm package is locked in [package-lock.json](package-lock.json) and carries its own Apache-2.0 license. Optional interoperability tests use the separately installed [MCP TypeScript SDK](https://github.com/modelcontextprotocol/typescript-sdk). Neither dependency is included in the application or the offline demo.

## Community documents

The [code of conduct](CODE_OF_CONDUCT.md) uses the [Contributor Covenant 2.0](https://www.contributor-covenant.org/version/2/0/code_of_conduct/) by Coraline Ada Ehmke and contributors, licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). FaderWeave contributors supplied reporting instructions and the license note.

## Future imports and distribution

For each import, record the source repository, exact revision, upstream and destination paths, applicable license, copyright holders and dated changes. Preserve original notices and mark modified files. Review nested dependencies and assets separately.

Section 13 of the [AGPL v3](LICENSE) and [GPL v3](LICENSES/GPL-3.0-only.txt) permits combining works under these licenses. Each part retains its applicable terms. The AGPL network-interaction requirements apply to the combination as described in GPL v3 section 13. For applicable releases, provide the corresponding source, including the required build and installation scripts. Where applicable, prominently offer remote users free access to the source matching the running version.
