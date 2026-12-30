# Security policy · 安全策略

**[Report a vulnerability privately](https://github.com/CZL-Homelab/FaderWeave/security/advisories/new)**

请通过上面的 GitHub 私密入口提交漏洞。不要在公开 Issue、讨论区或 PR 中粘贴访问码、完整启动链接、会话、录音或复现敏感细节。

## Scope and reporting

During preview development, fixes target `main` and the newest preview. Older previews receive no separate backports. Please report problems in Studio, its recorder or remote controls, the console, launchers, Hydra adapter, MCP reader, build scripts or published packages.

Include the affected version or commit, operating system, mode, expected behavior, observed impact and a minimal reproduction using synthetic inputs. If a credential was exposed, rotate it at the issuing service first. Never include a live credential in the report. Maintainers will coordinate a fix and disclosure through the private advisory.

For a defect isolated to an upstream component, follow its own disclosure process. If the integration is affected or ownership is unclear, start here. For ordinary setup and compatibility issues, see [support](SUPPORT.md).

## Using the preview safely

- Studio starts with audio stopped. Choose hardware manually and review every assigned input and output before starting. Whole-device loopback includes other applications. Process capture includes descendants. Mute stops the strip's sends while the input remains open. Press **F8** in Studio to stop the mix. On Windows 0.10, **×** hides Studio in the tray. Mixing and recording continue. To exit, right-click the tray icon and choose **Exit FaderWeave**.
- The [control pad](docs/desktop.md#control-pad) is a second local window with access to assigned channel names, mute, gain and meters. Anyone at that display can unmute a channel. Lock prevents accidental touches and can be undone from the pad. Closing the pad leaves the mix running. No network listener is added.
- The [optional remote launcher](docs/remote.md) needs a trusted HTTPS certificate for one selected private adapter. Never bypass browser warnings, publish the key, QR or access logs, or forward the port. Match all six digits before approval. Approved devices see assigned aliases and meters. Granting a channel permits **unmute**. Lock prevents accidents, while revocation on the PC ends access. Stop sharing before leaving a trusted network. Do not attach real QR screenshots to reports.
- In Windows source builds, [Media input](docs/media.md) can play a selected file or make a direct HTTPS request after foreground approval. Use trusted hosts and files. The host sees your IP address and request. Keep private URLs out of reports. Review open sends and recordings before starting playback.
- Keep mixer XML and button files private. Review imported sends, device matches and button actions before applying. Use synthetic XML when reporting an [import problem](docs/desktop.md#import-voicemeeter-xml).
- [Global shortcuts](docs/desktop.md#global-shortcuts-and-the-system-tray) are opt-in per button. An active shortcut can unmute or reroute an input while you work in another app. Avoid binding the same action in two mixers. Minimized Studio keeps its streams open. Use the tray menu to stop or exit. The tray mute icon refers to a single Studio input. Other applications can continue to capture the microphone.
- Keep the WebView2 profile and saved scenes private. The desktop app stores aliases and device fingerprints locally. Include only synthetic device information when reporting a defect. Local development builds are unsigned. See [the desktop guide](docs/desktop.md).
- Use a trusted workstation and keep Hydra and the FaderWeave console on loopback. Do not forward either listener. Confirm which local process owns Hydra's port before entering the access code.
- The live launch link grants access to names, source descriptions and mix activity for one run. Stop the terminal with **Ctrl+C** to invalidate it. Replace an exposed Hydra code in Hydra itself.
- [MCP inspection](docs/mcp.md) is off by default. Keep the checkout private to your OS account. Access to the session key can expose settings and activity. Only authorize clients you trust.
- Check routing at the receiving endpoint. The graph predicts signal gates. Solo, monitoring, effect tails and downstream applications can affect what is heard.

## Downloads

The [v0.10.0-dev Windows preview](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev) is **unsigned**. [Verify the ZIP](docs/desktop.md#download-and-verify) against `SHA256SUMS.txt` from the same release. The [v0.1.0 browser tools](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0) have a separate checksum list. Preview attachments can be replaced. A checksum alone cannot authenticate the publisher.
