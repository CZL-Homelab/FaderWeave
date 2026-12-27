# Studio for Windows

[Home](../README.md) · [中文快速上手](desktop-quickstart.txt) · [Signal path](architecture.md#native-windows-mixer) · [Tests](verification.md#desktop-checks)

Studio is the desktop app under development on `main`. It uses an independent stereo mixer and the Windows Audio Session API (WASAPI). The [v0.1.0 preview](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0) contains the browser tools only.

## Build and launch

Target Windows 11 x64 with the [Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/). To build from a source checkout, use PowerShell 7, Node 24, Visual Studio 2022 or later with the Desktop development with C++ workload, Windows SDK 10.0.22621 or later and CMake 3.24 or later. Use the default Visual Studio generator. The build script looks for CMake on PATH and in Visual Studio. It runs from the repository root.

```powershell
.\scripts\build-desktop.ps1 -SelfTest
.\.private\windows-x64\Release\FaderWeave.exe
```

The first command builds the application, runs four device-free native tests and exercises a hidden WebView with an isolated profile and in-memory signals. The second launches the app normally. It starts stopped with no device assignments. Run it as a standard user.

CMake downloads the [pinned WebView2 SDK](../third_party/upstreams.json) from NuGet on the first build. For an offline build, prefill `.private/sdk-webview2/` with the exact lowercase `microsoft.web.webview2.1.0.4443.33.nupkg`. [The build](../apps/windows/desktop.cmake) checks its SHA-256 on every configure. Node packs the interface into the executable. Runtime requirements are Windows and WebView2. No Node service, npm install, Hydra installation or bundled driver is involved.

## Try the mixer

Choose **Silent test**. The native engine creates four synthetic inputs and renders to two memory buses. Mute the mic. The input meter can keep moving while the route to A2 turns dashed. Music should still reach A2. Try soloing the muted mic. All paths close until the mic is unmuted or solo is cleared. End the test to restore your working mix.

| Control | Effect |
| --- | --- |
| **1** or **2** | Switch between the mixer and routing graph outside editable fields. |
| **A1** through **A4** or **Matrix** | Toggle one send. Select the strip to adjust its send level. |
| Drag an input jack onto a bus | Toggle a connection. Escape cancels the drag. Moving the node itself only changes layout. |
| Double-click a fader | Set it to 0 dB. The bottom position cuts the signal. |
| **Ctrl+Z**, **Ctrl+Shift+Z** | Undo or redo mix changes in the current configuration. |
| **Ctrl+S** | Save a scene, including while mixing. |
| **F8** | Stop the audio engine while the app has focus. Closing the window also stops it. |

## Connect real devices

1. Lower the headphone mix. Select **Devices** and choose 1–8 input strips and 1–4 buses. Leave unused endpoints unassigned. Give strips meaningful names. The default names are suggestions.
2. For input, choose a recording endpoint, a playing application and its children, or the entire playback mix of another device. For output, choose a playback endpoint. Select **Apply**. Changing a device clears that strip’s sends and resets its settings. Check the new levels before reconnecting.
3. Enable sends with the buttons, graph or matrix. Select **Start mix**. Review every input, output and open route before choosing **Start audio**. All assigned endpoints open, including muted or disconnected strips. Mute cuts the sends in this app. Use **Stop mix** to close the streams.
4. Check the destination independently. The bus meters describe the samples leaving this mixer. A downstream app or device can resample, mix or discard them. Other applications can continue to use the microphone.

### Example for sharing music on a call

If a virtual cable is already installed, assign its playback side to A2 and select its recording side as the microphone in the call application. Send both the mic and player to A2. Leave the caller off A2. Monitor on headphones. If the player already uses those headphones, leave its A1 send off to avoid hearing it twice.

[Process loopback](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/) copies playback and includes the selected process tree. A browser can play several tabs through a single audio process. Whole-device loopback includes every sound rendered there, potentially including the call. Studio rejects repeated endpoints and direct output-to-loopback connections. It cannot detect acoustic feedback, every overlap between process trees or a loop through the two sides of an external cable.

### Scenes and privacy

Save up to 24 named scenes. The app stores aliases, endpoint fingerprints, processing, faders and routing in the local WebView2 profile under `%LOCALAPPDATA%\FaderWeave\WebView2`. Treat the profile as private. Application selections and their enabled sends, raw endpoint paths, discovered names, audio and Hydra codes are excluded from scenes. Reassign and reconnect applications after loading. Loading a scene never starts audio. Save before closing the window.

When Studio is stopped, choose **Hydra** to observe a separately running local mixer. Use **Tools → Dashboards** and the code from **Settings → Remote**. Leave LAN Remote off. The observer accepts only local connections to the selected port. **Back to Studio** disconnects it and restores your mix. Hydra's own mute and solo behavior [differs from Studio](architecture.md#how-to-read-a-path).

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Application missing | Start playback and rescan. Select the audio-producing process. Elevated or protected streams may be unavailable. |
| Input meter moves, bus is quiet | Check assignments, strip mute, other solos, send level, bus fader and bus mute. The input meter precedes mute. |
| Device missing or busy | Stop, rescan and reassign. Check Windows microphone permissions, shared mode and support for stereo conversion. A failed stream stops the mix without selecting another device. |
| Doubled playback or feedback | Stop with F8. Check original app playback, overlapping captures, speaker bleed and virtual cable paths before restarting. |
| Buffer resyncs | A clock gap can occur when playback pauses or a device falls behind. Check for persistent counts during continuous playback. The displayed buffer size is in frames, not a latency measurement. |
| Window fails to start | Verify the x64 WebView2 Runtime, then run the hidden test above. |

For a local, unsigned package with corresponding source, see [packaging](releasing.md#local-desktop-build). Please keep access codes, private labels, profiles and recordings out of reports.
