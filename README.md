<p align="center">
  <img src="docs/images/faderweave.svg" width="100%" alt="FaderWeave · 织声台 — One mix, two views.">
</p>

<p align="center">
  <a href="https://github.com/CZL-Homelab/FaderWeave/actions/workflows/checks.yml"><img src="https://github.com/CZL-Homelab/FaderWeave/actions/workflows/checks.yml/badge.svg?branch=main" alt="FaderWeave checks"></a>
  <a href="https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev"><img src="https://img.shields.io/badge/preview-v0.10.0--dev-a99afa?style=flat" alt="Preview v0.10.0-dev"></a>
  <a href="https://nodejs.org/"><img src="https://img.shields.io/badge/Node.js-%E2%89%A522.14-65dfbb?style=flat" alt="Node.js 22.14+"></a>
  <a href="THIRD_PARTY_NOTICES.md"><img src="https://img.shields.io/badge/license-AGPLv3_%2B_GPLv3-7896b9?style=flat" alt="AGPL-3.0-only and GPL-3.0-only components"></a>
</p>

<p align="center">
  <strong>English</strong> · <a href="README.zh-CN.md">简体中文</a>　 · 　<a href="https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev">Downloads</a> · <a href="docs/architecture.md">Architecture</a> · <a href="https://github.com/CZL-Homelab/FaderWeave/discussions">Discussions</a>
</p>

**FaderWeave** is a Windows mixer with two synchronized views. Mix a microphone and a player on separate strips, send one to headphones and both to a chat mix, then trace each path in the routing graph.

**[Engineering principles](docs/principles.md) · Put performance first. Optimize end to end. Stay reliable. Deliver complete workflows.** Design for 24/7 use while leaving resources for games and work. Keep sound and controls responsive under load.

![Desktop Studio in Silent test with four synthetic signals, two memory buses and input processing](docs/images/studio-en.png)

**0.11 development branch** · The [single audio canvas](docs/node-studio.md) uses familiar ComfyUI gestures for inline controls, selection, frames and group bypass. Switch to compact strips and hide unused channels. Windows also has [local and HTTPS media input](docs/media.md). The [roadmap](docs/sound-and-routing.md) lists upcoming interactions and hardware checks.

## Quick start

### Windows desktop preview · v0.10.0-dev

**[Download Studio for Windows 11 x64](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/FaderWeave-0.10.0-dev-preview-x64-622012bd.zip)** · [SHA-256 checksums](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/SHA256SUMS.txt) · [Matching source](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/FaderWeave-0.10.0-dev-source-622012bd.zip)

This preview is **unsigned**. [Verify the ZIP](docs/desktop.md#download-and-verify), extract the entire folder and open `FaderWeave.exe`. Studio uses WebView2 and mixes up to **8 inputs × 8 outputs** at 48 kHz without Node or Hydra. You can also [build from source](docs/desktop.md#build-and-launch).

**Check your build** · Open **? → Help & version**. The Windows download above shows **Preview** and a source revision beginning with `622012bd`. [How to read the build details](docs/desktop.md#build-identity).

Studio starts stopped. Try **Silent test** first. For real audio, choose **Devices**, manually assign an input and a playback device, enable **A1**, then review and confirm **Start mix**. Press <kbd>F8</kbd> in the app to stop. App capture keeps the original playback. A chat app needs an existing virtual cable or another suitable recording endpoint. [Setup, signal paths and troubleshooting](docs/desktop.md).

**On Linux?** [Try the early PipeWire version](docs/linux.md). Build it from source or as a deb, rpm or AppImage.

**On a Mac?** [Try the early Core Audio version](docs/macos.md). It is available as source only.

#### Insert effects on a cable

Choose **Interview → FX canvas**, select a send and apply **Parallel · Warmth**. Select a cable before adding an effect or drag between ports. Use the inspector to reorder nodes, edit parameters or bypass one effect. Compare **A Dry / B Wet**. Stopping Interview restores your draft. To keep changes, edit outside rehearsal and save a scene. The 0.10 preview offers 26 processors and 11 templates. Try two-tap echo or short convolution on a send or bus. [Canvas guide and limits](docs/node-studio.md)

![Parallel room reverb on one send with the XY inspector](docs/images/effects-en.png)

To record one bus, select **A2 → Recorder**. Confirm a new file locally. [Recording controls and limits](docs/node-studio.md)

**Compare mixes** · In Interview, check [programme loudness and true peak](docs/programme-meter.md), compare [matched synthetic clips](docs/audition.md) and preview [one listener](docs/listener-submix.md) at a time. [Music ducking](docs/music-ducking.md) uses that listener’s voice sends on the B copy only. Choose broadband attenuation or [500 Hz dynamic EQ](docs/dynamic-eq.md). This silent comparison leaves live audio and recording untouched. [Sound and routing roadmap](docs/sound-and-routing.md)

[Routing and live controls](docs/routing-controls.md) · Trace a silent path, follow a restarting app, hold to talk, recall selected levels and align outputs.

#### Run an interview from a second display

With audio stopped, choose **Interview** to rehearse a host mic, phone, tablet, OBS return and player with five independent synthetic inputs. Move **Control pad** to another display on this PC. Star the guest and the A2 program bus to bring both into **Favorites**. Mute the guest and check that the other three program sources stay connected. Press <kbd>F8</kbd> to return to your draft.

![Interview rehearsal with the guest phone muted and three blocked sends](docs/images/interview-en.png)

Zoom with the wheel, drag the canvas to pan and click a cable to adjust its send. **Trace selection** filters the drawing without changing the mix.

**Quick panels** · During a mix or rehearsal, choose **Add to panel** on a selected channel or open **Control pad → Panel → Meeting → Edit**. Pair mic mute and 1 dB gain controls with stereo levels, clip risk, paths, sends, effects, recording time, shortcut status or engine load. Choose **Done** to save. Use **Locate** on a parameter card to return to its processor in the FX canvas. On Windows you can [pin the panel, shrink it or bring it back from the tray](docs/quick-panel.md). Choose **Open pad 2** in the expanded Windows pad for a second layout with its own lock.

Open **Appearance** beside the language button to [preview four themes, customize an accent or choose light and dark system palettes](docs/themes.md). Confirm a theme with Enter or cancel with Esc. The pad follows Studio by default. Use its palette to choose a separate theme or **Follow Studio** again. The phone keeps its own built-in theme choice at the bottom of the page.

#### Keep the game in focus

<img src="docs/images/phone-en.png" width="270" align="right" alt="Phone controls for synthetic sources with a read-only guest channel and muted music">

Run **Start-Remote.cmd** with Node 24, then choose **Interview → Phone → Create invite**. Press Enter in the launcher for local rehearsal. Choose **2** for a private IPv4 adapter and an HTTPS certificate already trusted by the phone. [Set up pairing](docs/remote.md).

Scan once, compare the six digits and select exactly which channels the device may edit. Pin frequently used inputs and outputs together. Monitor levels, mute a mic or trim a channel in 1 dB steps. All grants end with the mix. The optional listener stays off until you create an invitation.

- [Web and Android control API](docs/control-api.md) · [OpenAPI 3.1](docs/control-api.openapi.json)
- [Audio node workflows](docs/node-studio.md) with independent effects, mixers and notes on sends and output buses
- [Multi-device roadmap](docs/multi-device.md) for Android and network microphones

<br clear="right">

#### Bring a Voicemeeter mix into Studio

1. Save your current scene and stop mixing. Choose **Import XML** and select a mixer settings file, `MacroButtonConfig.xml`, or both. Review the preview before replacing the draft or just its buttons.
2. Try the imported mix with **Silent test**. Open **Macros** to check supported buttons and shortcuts. Stop the test to restore the draft.
3. Check any device matches, assign remaining devices manually and review the sends. Save the scene with <kbd>Ctrl</kbd> + <kbd>S</kbd>. Import runs locally and never starts audio or saves a scene automatically.

The importer targets Potato’s 8 × 8 layout. [Check the supported settings and button actions](docs/desktop.md#import-voicemeeter-xml) before switching over. Virtual drivers, VBAN and proprietary effects stay outside Studio.

#### Mix in the background

Shortcuts work inside Studio by default. For a button you want to use from another app, enable **Global** in the import preview or **Macros**, then save the scene. During mixing or a silent test, check for **Active**. If another app owns the shortcut, release it there and choose **Retry**, or pick a different key.

**Windows 0.10** · **−** minimizes to the taskbar. **×** hides Studio in the tray. Mixing and any active recording continue. Left-click the icon to restore Studio. Right-click to stop or exit. Bare <kbd>F8</kbd> stops audio with Studio focused. The [older 0.9 download](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.9.0-dev) minimizes to the tray and exits on close. [Shortcuts and tray controls](docs/desktop.md#global-shortcuts-and-the-system-tray)

Select a [device on a strip or graph node](docs/desktop.md#change-one-assignment) to browse, filter and review candidates while mixing. On Windows, **Review live swap** keeps the channel’s routing, effects and shortcuts. Ordinary reassignment stops the mix and clears affected routes. In **Signal path**, compare capture, pre-gate and processed peaks. Check Windows mute separately for the selected input and output.

### Browser preview · v0.1.0

The [earlier browser release](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0) contains the offline demo and browser tools only.

| Download | How to use it |
| --- | --- |
| **[Windows ZIP · v0.1.0](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.1.0/FaderWeave-0.1.0-Windows.zip)** | Extract the folder and double-click `Start-Demo.cmd`. Includes the live launcher, full source and licenses. |
| [Standalone demo](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.1.0/FaderWeave-Demo.html) | Save the HTML file and open it in Chrome or Edge. Works offline without installing Node or Hydra. |
| [SHA-256 checksums](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.1.0/SHA256SUMS.txt) | Compare the digest for your download with [PowerShell](docs/releasing.md#publish-deliberately). |

**Preview** · The demo uses simulated meters. It never records or plays sound. The live view observes a separately installed Hydra Mixer. Make live changes in Hydra. Switch the interface from Chinese to English with **EN**.

### Follow a signal in the demo

1. Choose **Share music** and mute **Microphone**. Select **V1 · Chat mix**. Music remains open.
2. Press <kbd>2</kbd> for **Routing**. The muted mic path is dashed. Select a node to trace its sends or drag it to rearrange the graph.
3. Open **Matrix** and connect **Call return** to **V1** to see the echo warning. Undo the edit and press <kbd>1</kbd> to return to **Mixer**.

![Routing view before muting the mic. Music goes to both V1 and H1 while call return goes only to H1.](docs/images/graph-en.png)

## Observe a local Hydra mix

In Studio, stop the local mix and choose **Hydra** to observe [Hydra Mixer v0.8.8](https://github.com/TicT4x/Hydra-Mixer/tree/8e4438a8e7773477827421d7fd02f50e1510835e) on this computer. For the separate browser launcher use [Node.js](https://nodejs.org/) 24 or a compatible version from 22.14 onward. Neither observer can edit Hydra.

1. In Hydra open **Tools → Dashboards**. Leave LAN Remote off. Find the eight-character code under **Settings → Remote**.
2. Double-click **Start-Hydra.cmd** and enter the code in the terminal. Input is hidden. Keep the full launch link private.
3. Change a fader in Hydra and watch both views update. Stop the console with <kbd>Ctrl</kbd> + <kbd>C</kbd>.

> [!WARNING]
> **Verify mute at the receiving end.** In Hydra, a soloed strip can pass audio despite mute. In Studio, mute wins over solo. Both can show activity before mute. If a Hydra scene restores sends by slot after a reorder, a different source may feed V1. Check the **Bus inputs changed** banner and the [tested example](docs/architecture.md#slot-identity-and-scene-changes).

<details>
<summary><strong>Run from source or use a custom Hydra port</strong></summary>

```sh
git clone https://github.com/CZL-Homelab/FaderWeave.git
cd FaderWeave
node start.mjs --open
```

| Command | Result |
| --- | --- |
| `node start.mjs --hydra --open` | Observe the loopback listener on port 6981. |
| `node start.mjs --hydra --hydra-port 7001 --open` | Use your configured Hydra port in place of 7001. |
| `npm run build:demo` | Write a standalone demo to `dist/FaderWeave-Demo.html`. |
| `npm run check` | Run source checks and Node tests from a Git checkout. |

</details>

## Explore and contribute

- **[MCP tools](docs/mcp.md)** · Inspect anonymous settings, sends and levels. Live access is off by default.
- **[Verification](docs/verification.md)** · The Windows test peer exercises upstream DSP and Remote with synthetic inputs. Physical devices, driver changes and real calls still need [hardware checks](docs/verification.md#hardware-checklist).
- **[Contribute](CONTRIBUTING.md)** · Read the [code map](AGENTS.md), [roadmap](docs/architecture.md#next-milestones) and [changelog](CHANGELOG.md). English and Chinese are welcome.
- **[Issue registration and labels](docs/feedback-register.md)** · Find existing reports, choose a form and see how maintainers classify feedback.
- **[Get help](SUPPORT.md)** · [Report a bug](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose) or [report a vulnerability privately](SECURITY.md).

## Credits and licenses

Studio uses FaderWeave’s own mixer. The optional observer speaks the Remote protocol of [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer) by **Til**. The graph adapts layout, traversal and animation algorithms from [AudioRouter](https://github.com/MrDesjardins/audiorouter) by **Patrick Desjardins**. Thank you to both communities. FaderWeave is independently maintained.

Original work is [AGPL-3.0-only](LICENSE) unless otherwise marked. The three adapted graph modules retain [GPL-3.0-only](LICENSES/GPL-3.0-only.txt). See [notices and changes](THIRD_PARTY_NOTICES.md) and [pinned revisions](third_party/upstreams.json).
