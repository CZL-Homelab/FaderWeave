# <img src="apps/console/mark.svg" width="34" alt=""> FaderWeave · 织声台

**One mix, two views.** Follow a signal from the fader to the people who might hear it.

[简体中文](README.zh-CN.md) · [How it works](docs/architecture.md) · [MCP](docs/mcp.md) · [Verification](docs/verification.md) · [Credits](THIRD_PARTY_NOTICES.md)

FaderWeave pairs a channel-strip mixer with a routing graph for Windows. Both views use the same mix. Select a microphone, switch views and see which outputs it feeds. Trace a call return back to a chat mix to investigate an echo.

**0.1.0** includes an interactive simulation and a read-only connection to [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer) by Til. The graph adapts layout, path traversal and animation algorithms from [AudioRouter](https://github.com/MrDesjardins/audiorouter) by Patrick Desjardins.

![Demo mixer with four input strips, two outputs and the microphone inspector](docs/images/mixer-en.png)

## Try it in a minute

1. Download the [source ZIP](https://github.com/CZL-Homelab/FaderWeave/archive/refs/heads/main.zip) and extract it, or clone the repository. Use [Node.js](https://nodejs.org/) 24 or a compatible version from 22.14 onward. The app has no runtime npm dependencies.
2. On Windows, double-click **Start-Demo.cmd**. From a terminal, run `node start.mjs` and open the loopback link it prints. Click **EN** to switch from Chinese to English.
3. Choose **Share music**. Mute **Microphone**. Select **V1 · Chat mix** and look at the open inputs. Music still goes through.
4. Press **2** for **Routing**. The microphone path is dashed. Drag a node or use **Arrange**. Open **Matrix** for a compact view of all sends. Press **1** to return to **Mixer**.

The demo uses synthetic levels. It captures and plays no sound. Double-click a fader for 0 dB, undo an edit or reload to reset. Try **Solo + mute** to see why the mute button alone can be misleading.

**Want a single file?** Run `node scripts/build-demo.mjs` and open `dist/FaderWeave-Demo.html` in a current browser. The simulation and license texts work offline without a server. To stop a running local console, press **Ctrl+C** in its terminal.

![Routing view showing the microphone and music feeding V1 and three sources feeding headphones](docs/images/graph-en.png)

## Observe a local Hydra mix

Use a separately installed Hydra Mixer. The protocol target is [v0.8.8](https://github.com/TicT4x/Hydra-Mixer/tree/8e4438a8e7773477827421d7fd02f50e1510835e). FaderWeave ships no drivers and makes no mixer changes.

1. In Hydra, open **Tools → Dashboards** to start the local listener. Leave LAN Remote off. Look up the eight-character code under **Settings → Remote**.
2. Run **Start-Hydra.cmd** or `node start.mjs --hydra --open`. If you changed Hydra's port, append `--hydra-port 7001` with your actual port. The default is 6981.
3. Enter the code in the terminal. Input is hidden. Keep the local launch link private. Adjust the mix in Hydra and watch the two views update. Stop with **Ctrl+C**.

> **Check the receiving end before relying on mute.** In the tested Hydra engine, solo can override strip mute. Meters may show pre-mute activity. A configured path, a meter or a source label cannot prove what another person hears. After a reconnect or ambiguous source change, check the source in Hydra and select it again.

Watch for a **Bus inputs changed** banner after a scene recall. A scene can restore sends by slot even when a different source now occupies the slot. Open the matrix to review the affected buses. [See the tested example](docs/architecture.md#slot-identity-and-scene-changes).

The live integration has been tested against a separate build of the upstream Remote server and DSP with synthetic inputs. Physical device changes, drivers and real calls still need [hardware verification](docs/verification.md#hardware-checklist). Optional [MCP inspection](docs/mcp.md) is off by default.

## Development

From a Git checkout, run the first command for source checks and Node tests. The last two install the browser test dependency and exercise an existing Chrome or Edge installation.

```sh
npm run check
npm ci --ignore-scripts
npm run test:browser
```

See [the architecture and next steps](docs/architecture.md), [verification guide](docs/verification.md) and [contributing guide](CONTRIBUTING.md).

## Upstream projects and licenses

Thank you to **Til** and **Patrick Desjardins** and the contributors to both projects. FaderWeave is independently maintained. No affiliation or endorsement is implied.

| Project | Role | Terms |
| --- | --- | --- |
| [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer) | Separately running audio engine and Remote protocol | [Upstream AGPL v3](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/LICENSE) |
| [AudioRouter](https://github.com/MrDesjardins/audiorouter) | Three adapted graph modules | [GPL-3.0-only](LICENSES/GPL-3.0-only.txt) |

Original FaderWeave work is licensed under [AGPL-3.0-only](LICENSE) unless otherwise marked. The adapted modules retain their own terms. See the [copyright notices and dated changes](THIRD_PARTY_NOTICES.md) and [pinned revisions](third_party/upstreams.json).
