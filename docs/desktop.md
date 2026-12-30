# Studio for Windows

[Home](../README.md) · [中文快速上手](desktop-quickstart.txt) · [Signal path](architecture.md#native-windows-mixer) · [Tests](verification.md#desktop-checks)

Studio uses an independent stereo mixer and the Windows Audio Session API (WASAPI). The [v0.10.0-dev desktop preview](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev) runs on Windows 11 x64 with the [Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/). The earlier [v0.1.0 preview](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0) contains the browser tools only.

## Download and verify

Download the **[unsigned Windows ZIP](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/FaderWeave-0.10.0-dev-preview-x64-622012bd.zip)** and [SHA256SUMS.txt](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/SHA256SUMS.txt) from the same release. In PowerShell, open the download folder and run

```powershell
Get-FileHash -Algorithm SHA256 -LiteralPath .\FaderWeave-0.10.0-dev-preview-x64-622012bd.zip
```

Compare the full digest with the line for the x64 ZIP. If it differs, stop. The checksum verifies file integrity. The executable has no publisher signature. The [matching source](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/FaderWeave-0.10.0-dev-source-622012bd.zip) is also included as `Source.zip` inside the package.

Extract the whole folder and run `FaderWeave.exe` as a standard user. Studio opens with audio stopped. Try **Silent test** first. To use hardware, stop the test, open **Devices**, choose an input and playback device manually, enable the desired send, then review and confirm **Start mix**.

## Phone control

Start the [optional companion](remote.md) with `Start-Remote.cmd` and Node 24. Enter selects local rehearsal, while option 2 selects a private LAN adapter and requires a server certificate trusted by the browser. Generate an invite from a running mix or Interview. The phone starts read-only after approval. Choose the channels it can mute, unmute and trim. A normal launch keeps networking for phone control off. See the [control contract](control-api.md).

## Build and launch

To build from a source checkout, use PowerShell 7, Node 24, Visual Studio 2022 or later with the Desktop development with C++ workload, Windows SDK 10.0.22621 or later and CMake 3.24 or later. Use the default Visual Studio generator. The build script looks for CMake on PATH and in Visual Studio. It runs from the repository root.

```powershell
.\scripts\build-desktop.ps1 -SelfTest
.\.private\windows-x64\Release\FaderWeave.exe
```

The first command builds the application, runs device-free native tests and exercises a hidden WebView with an isolated profile and in-memory signals. The second launches the app normally. It starts stopped with no device assignments. Run it as a standard user.

CMake downloads the [pinned WebView2 SDK](../third_party/upstreams.json) from NuGet on the first build. For an offline build, prefill `.private/sdk-webview2/` with the exact lowercase `microsoft.web.webview2.1.0.4443.33.nupkg`. [The build](../apps/windows/desktop.cmake) checks its SHA-256 on every configure. Node packs the interface into the executable. Runtime requirements are Windows and WebView2. No Node service, npm install, Hydra installation or bundled driver is involved.

## Build identity

Open **? → Help & version**. The first line gives the version from [package.json](../package.json). The next line shows the channel and a selectable commit. Report both when comparing builds.

| Channel | How to select it on Windows |
| --- | --- |
| Development | Run `.\scripts\build-desktop.ps1`. This is the default. |
| Preview | Pass `-Channel preview` from a clean Git checkout when preparing a [reviewed preview](releasing.md#local-desktop-build). |
| Local custom build | Pass `-Channel custom`. Keep personal settings and launch automation outside the source and public packages. |

Windows uses separate build directories under `.private` for the three channels. The default is `windows-x64`. The others append `-preview` or `-custom`. For direct CMake builds on any desktop platform select `-DFW_BUILD_CHANNEL=development`, `preview` or `custom`. CMake remembers that selection in the build directory. The channel describes the intended use. It does not authenticate a publisher, install a login task or authorize opening devices.

A modified checkout shows its base commit and **Local changes**. A source ZIP or tarball made with `git archive` can show **Archive origin** from the exported commit marker. That identifies the export, even if you edit the extracted files. Copies with no valid revision display **Unknown**. Build scripts only check Git in the source root, never the parent of an extracted directory. Studio reads the embedded result offline.

## Try the mixer

In a new mix, choose **Silent test**. The native engine creates four synthetic inputs and renders to two memory buses. Mute the mic. The input meter can keep moving while the route to A2 turns dashed. Music should still reach A2. Try soloing the muted mic. All paths close until the mic is unmuted or solo is cleared. End the test to restore your working mix.

| Control | Effect |
| --- | --- |
| **1** or **2** | Switch between the mixer and routing graph outside editable fields. |
| **A1** or another bus button, or **Matrix** | Toggle one send. Select the strip to adjust its send level. |
| Drag an input jack onto a bus | Toggle a connection. Escape cancels the drag. Moving the node itself only changes layout. |
| Double-click a fader | Set it to 0 dB. The bottom position cuts the signal. |
| **Ctrl+Z**, **Ctrl+Shift+Z** | Undo or redo mix changes in the current configuration. |
| **Ctrl+S** | Save a scene, including while mixing. |
| **Signal path** | [Trace a pair, follow one Windows app, hold to talk or mute, recall selected levels and align outputs](routing-controls.md). Available in the 0.10 preview. |
| **F8** | Stop the audio engine while the app has focus. In 0.10, **×** hides Studio and keeps mixing and recording. To quit, choose **Exit FaderWeave** in the tray. |

## Effects and recording

Use the [canvas guide](node-studio.md) to insert effects on sends or master buses, compare dry and processed signals and record one post-limiter bus. An interview rehearsal can write a synthetic WAV only after you explicitly start recording and choose a new file. No graph, preset, macro, phone or scene can authorize a take.

## Interview rehearsal

While stopped, choose **Interview**. The app uses five synthetic inputs, without importing any current shortcut or scanning devices. A1 monitors all five. A2 sends the host, guests and player to a simulated OBS destination. The OBS return only feeds A1. A3 and A4 feed the phone and tablet respectively. Each guest hears the other sources without their own voice. The [routing table](multi-device.md#five-sources-one-interview) shows every assignment.

Try connecting the phone to A3. The warning identifies a possible echo even if the phone is muted. Undo to remove the route. These warnings belong to the rehearsal template. Studio cannot recognize every external feedback path. Stop the test with **F8** to recover the previous view, draft and undo history. No real phone, recording or OBS instance participates.

In **Routing**, click a cable or use the two selectors below the canvas. Check the path status, switch the send or adjust its gain. **Trace selection** narrows the drawing to one channel. Zoom around the pointer with the wheel, drag the background to pan or click the zoom percentage for actual size. Changing the view leaves the audio matrix intact.

## Control pad

Choose **Control pad** and drag the new window to another screen on this computer. Start a real mix after reviewing devices, or choose **Interview** for a silent rehearsal.

- **Inputs** and **Outputs** show assigned channels, mute, gain, peak level and the number of open paths out of configured sends. Input meters remain pre-mute.
- Star channels from either bank to group them under **Favorites**. The list belongs to this window and run. **Lock** prevents accidental edits on the pad. Main-window edits, shortcuts and emergency stop remain available.
- Open **Panel → Meeting → Edit** or choose **Add to panel** on an assigned strip. Pick a node and a field, press **+** and choose **Done** to save. Each layout holds eight cards. Only mute and gain can allow writes. Add stereo or clip risk on a channel, effects on a send or bus, or **Studio · Status** for recording, shortcuts and load. A source that no longer matches needs explicit reassignment. See [quick panel](quick-panel.md) for layout and binding rules.
- On Windows, select **Compact** to hide the layout tools and **Expand** to restore them. The pin keeps the pad on top until unpinned or closed. **Show control pad** in the tray recovers the window without unlocking it.
- Choose **Open pad 2** at the bottom of the expanded Windows pad. Both pads control the same mix. Each has independent layouts and locks. Closing one releases its controller. The tray can recover either pad. See [window checks](quick-panel.md#stage-3-acceptance).
- In the **FX canvas** select a processor on an assigned send or bus and choose **Add to panel**. Pick one parameter on the pad. Its read-only card follows that processor for this run. Use **Locate** on the unlocked pad to return to that processor and parameter. Rebind it explicitly in **Edit** after a replacement or scene change.
- Linux and macOS use the regular pad window. The Windows pin and compact controls stay hidden there. Linux shortcut availability follows the desktop host. A visible layout with only settings leaves background meter polling at its idle rate on all three hosts, subject to independent phone demand on Windows.
- Use minus and plus for 1 dB steps. The pad displays state confirmed by Studio. Recheck the shown value after concurrent edits. Check actual sound independently at the destination.
- Hide Studio with **×** to leave the pad visible. Closing the pad releases that view and keeps mixing. **F8** in any of these windows stops mixing. Exiting Studio closes all pads.

The pad uses the local desktop host. It opens no network listener. A click on a separate Windows window can move keyboard focus away from a game. Use global shortcuts for hands-off control. See [multi-device plans](multi-device.md) for cross-device access.

## Import Voicemeeter XML

1. Save your current scene, stop the mix and choose **Import XML**. Select a mixer settings XML, a separate `MacroButtonConfig.xml`, or both. The mixer export alone does not contain your buttons.
2. Review the layout, sends, buttons and warnings. Check **Global** only for [shortcuts you want to use in other apps](#global-shortcuts-and-the-system-tray). If available, **Match devices** scans for unique, exact matches to physical device names. Review the check marks before applying. Choose **Clear** to discard all matches and assign devices yourself.
3. Choose **Apply import**. Confirm again if prompted. A mixer import replaces the draft, including its buttons, and binds any reviewed matches. A buttons-only import checks the actions against the current layout and replaces its button set. If no usable buttons remain, Studio blocks the buttons-only import.
4. Use **Silent test** to check the imported mixer with synthetic inputs and memory outputs. Follow sends in the matrix and try a button in **Macros**. Press **F8** to restore the draft, discarding test edits.
5. Open **Devices** to assign unmatched and virtual slots. For instance, use a playing application for a VAIO input and the playback side of an existing virtual cable for B1. The first assignment to an imported slot keeps its sends. Changing or clearing a bound device clears its sends and removes buttons that reference it.
6. Check the routing and levels, then save the scene with **Ctrl+S**. [Start the mix](#connect-real-devices) separately when ready. Import works offline, leaves the XML intact and never starts audio or saves a scene automatically.

### Compatibility

The main target is Potato with eight inputs and buses **A1–A5** and **B1–B3**. Studio also recognizes matching 5 × 5 Banana and 3 × 2 Standard layouts. Support depends on the exported fields. A bus label alone cannot create a virtual recording device.

**Source builds after 0.10** can also update a stopped scene. Load it, choose **Import XML**, select the mixer file and check **Update effects only**. Expand **Effect nodes and source values**. Review the matched paths before confirming **Update FX** twice. This replaces entire matching chains. Devices, routing, gains, mutes, macros and the button file stay untouched. Use Undo before saving to discard the edit. A layout mismatch blocks this mode. A changed alias or send, a closed FX graph or a recorder on the target skips the affected scope.

| Setting | What Studio uses |
| --- | --- |
| Strips and buses | Labels, fader levels, mute and mono. Inputs also support solo. A bus can swap left and right channels. |
| Sends and layers | On/off assignments and per-bus levels. Studio subtracts the strip fader from each layer level to get the send gain. For example, a −9 dB layer on a −6 dB strip gives a −3 dB send. |
| Input processing | Basic exports retain strip gate and compressor switches. Detailed exports create separate send nodes for gate timings, compressor settings, denoiser and voice color when available. Studio turns off the equivalent strip gate and compressor as it moves them to the graph. |
| Equalization | Stereo bell bands with matching settings on both sides and three-band virtual input controls. A changed band can stay bypassed when its source EQ is off. Split, surround and unsupported filter modes require review. |
| Wet returns | A positive active send and return can add a parallel reverb or first delay tap to an existing route. A disabled effect or zero return keeps a bypassed node. No new route is created. |
| External processing and transport | External FX stay disconnected. Pitch, karaoke, per-channel offsets, VBAN, MIDI, hardware patches and recorder settings cannot start from the file. |

Studio uses its own DSP. [The canvas guide](node-studio.md#xml-effects) explains the approximations and budget. Check the result at the destination before a call. The [sound and routing roadmap](sound-and-routing.md) covers future listening comparisons.

Use UTF-8 XML up to 2 MiB per file. The reader accepts the export format as plain records with a maximum of 32 levels, 32,768 elements and 128 attributes per element. It rejects DTDs, external entities, namespaces and processing instructions. An unsupported bus mode or out-of-range fader or send can also prevent mixer import. If the preview fails, check the export and selected file type. Keep personal presets and button files private.

For the original controls and parameter names, see VB-Audio’s [Voicemeeter Potato manual](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf) and [Remote API reference](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf). Studio reads the files locally and never sends commands to Voicemeeter.

## Macro buttons

**Imported buttons** must be two-position buttons (`type=1`). ON and OFF must each set the same switch to opposite values, such as `Strip[0].Mute=1` and `Strip[0].Mute=0`. The button toggles the current state, including after a manual edit. Supported switches are strip or bus mute, strip solo and strip sends. Studio discards initialization requests. It skips the whole button if either action is unsupported. A reserved, unsupported or duplicate shortcut leaves that button available by click.

**To make a button**, open **Macros** and choose **New button**. Pick a target and action, then choose **Add**. You can also enter requests directly. Strip and bus indices start at zero. Send names refer to the visible bus codes. Studio accepts up to 12 buttons with up to six requests per button.

| Example request | Effect |
| --- | --- |
| `Strip[0].Mute+=1` | Toggle mute on the first strip. |
| `Strip[1].Solo=0` | Turn off solo on the second strip. |
| `Strip[0].A1=1` | Connect the first strip to A1. |
| `Bus[0].Gain-=3` | Lower the first bus by 3 dB. |
| `Strip[0].Gain=-6` | Set the first strip to −6 dB. |

Click a pad or use its shortcut while Studio has focus. By default, shortcuts work inside Studio and pause during text entry. Use **Delete** in the shortcut field to clear a binding. Save the scene to keep edits. Buttons targeting applications last only for the current session.

## Global shortcuts and the system tray

To toggle a Studio input while another app has focus, create a button with the single request `Strip[0].Mute+=1` for the first input. Pick a free shortcut such as **Ctrl+F7**. If Voicemeeter MacroButtons already uses that combination, release it there or choose a different one.

1. Enable **Global** for the button in **Macros** or check it in the **Import XML** preview. Supported combinations are **Ctrl** with **F2**, **F3** or **F6–F11**, and **Ctrl+Shift** with a digit or letter except **S**, **Y** and **Z**. If the button says **Set key**, edit its shortcut first.
2. Save the scene with **Ctrl+S** outside a silent test. Existing buttons stay window-only until you opt in. Loading a scene restores your choices and keeps audio stopped.
3. Start mixing or run **Silent test**. Studio asks Windows to register each enabled shortcut once all its targets have assignments. Test signals count as assignments during a silent test. **Active** means Windows accepted the shortcut. **In use** means registration failed. Studio leaves the other app’s registration alone. Free the shortcut and choose **Retry** in **Macros**, or edit the button and enable **Global** on the new key.
4. Studio 0.10 keeps an icon in the Windows tray. **−** minimizes to the taskbar. **×** hides Studio while mixing and recording continue. Left-click to restore. Right-click to stop recording, stop mixing or exit. If the shell cannot create an icon, closing asks before exiting. Stopping releases global shortcuts. Bare **F8** stops audio in a focused Studio window. The 0.9 download still exits on close.

The development build uses the same status artwork for the Studio taskbar button, title bar and notification area. Windows receives both icon sizes at the current window DPI. The pinned shortcut while Studio is closed keeps its ordinary application mark. The Windows tray keeps the teal and purple FaderWeave mark. If exactly one eligible global button toggles a single input’s mute, the menu can toggle that input. Muting adds a red **×** at the lower right. Unmuting removes it. If the target is ambiguous or a change awaits confirmation, check the tooltip and **Macros**. Other gates can block the path, and other apps can still capture the microphone.

A light square marks a stopped engine and an amber **!** marks an engine failure. Recording uses a separate red dot at the upper right so mute stays visible. The [icon builder](../scripts/desktop-icon.mjs) draws each combination over the same mark at build time. The window holds one pair of icons. A change of state, display scaling or shell restart can replace the pair. The [hidden window test](../tests/desktop/tray_window_tests.cpp) compares the rendered icons with resources while a simulated notification area checks the shared handle. [Offline checks](../tests/tray-icons.test.mjs) compare the unaffected pixels and the corners at 16, 24 and 32 pixels.

Studio uses Windows shortcut registration without a keyboard hook. Minimizing hides the WebView and pauses meter updates to reduce background work. The audio engine keeps processing the current mix.

## Media input on Windows

Available in source builds after v0.10.0-dev. See the [player guide](media.md) for local audio, direct HTTPS files and playback controls.

## Change one assignment

In the 0.10 preview, click **Choose device** or the current device on a strip or graph node. Filter capture devices, applications and loopbacks or search by name. Windows can show the multimedia default, shared sample rate and channel count. A default marker never selects an endpoint. Occupied endpoints are disabled, including the opposite end of a loopback. Choose **Devices** while stopped to resize or rename channels.

Use ↓ from Search, Space to select and Enter to review. Esc cancels. Browsing, rescanning and selecting leave all streams alone. Recording and finalization allow browsing only. Review the old and new choices, current routes, mute, gain and shortcuts. A concurrent mix edit requires another review.

**Windows live swap.** While mixing, choose another recording device on a bound input or another playback device on a bound bus. Select **Review live swap**, check the destination and choose **Confirm live swap**. This opens the new endpoint, including a muted input. Open sends can transmit immediately. The changed channel can go briefly silent. Its name, wiring, effects, gain, pan, mute, hold keys, shortcuts and output timing stay in place. Other channels keep running. Phones with control over the changed channel need fresh approval. Save the scene to keep the new binding.

If preparation fails, Studio keeps the original binding. If a hardware device disconnects, click its name, rescan and use **Reconnect** after it returns, or review a replacement. Studio never switches to a default device automatically.

**Ordinary reassignment.** Use **Reassign offline** for a full reset, or the regular review for unassigned slots, applications, loopback and other platforms. **Stop all and recheck** ends the run, including remote grants and global keys. It rescans before updating the stopped draft. A missing or changed candidate needs another review. Failed verification leaves the old assignment in the stopped draft.

First assignment of an imported slot preserves its sends. Ordinary replacement or clearing of an endpoint discards affected sends, inserts and buttons, keeps a hard mute and clears undo history. Check the graph before a separate reviewed start. No automatic restart or fallback to a default device occurs.

## Connect real devices

1. Lower the headphone mix. For a new mix, select **Devices** and choose 1–8 input strips and 1–8 buses. Imported layouts keep their original dimensions. Leave unused endpoints unassigned. Give strips meaningful names.
2. For input, choose a recording endpoint, a playing application and its children, or the entire playback mix of another device. For output, choose a playback endpoint. Select **Apply**. Changing an assigned device while stopped clears that strip’s sends, resets its processing and removes affected buttons. A hard mute stays on. Check the new levels before reconnecting.
3. Enable sends with the buttons, graph or matrix. Select **Start mix**. Review every input, output and open route before choosing **Start audio**. All assigned endpoints open, including muted or disconnected strips. Mute cuts the sends in this app. Use **Stop mix** to close the streams.
4. Check the destination independently. The bus meters describe the samples leaving this mixer. A downstream app or device can resample, mix or discard them. Other applications can continue to use the microphone.

### Example for sharing music on a call

If a virtual cable is already installed, assign its playback side to A2 and select its recording side as the microphone in the call application. Send both the mic and player to A2. Leave the caller off A2. Listen through headphones on A1. If the player already uses those headphones, leave its A1 send off to avoid hearing it twice.

[Process loopback](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/) copies playback and includes the selected process tree. A browser can play several tabs through a single audio process. Whole-device loopback includes every sound rendered there, potentially including the call. Studio rejects repeated endpoints and direct output-to-loopback connections. It cannot detect acoustic feedback, every overlap between process trees or a loop through the two sides of an external cable.

### Scenes and privacy

Save up to 24 named scenes. The app stores aliases, endpoint fingerprints, processing, faders, routing and eligible macro buttons in the local WebView2 profile under `%LOCALAPPDATA%\FaderWeave\WebView2`. Treat the profile as private. Application selections, their enabled sends and associated buttons, raw endpoint paths, discovered device names, audio and Hydra codes are excluded from scenes. Reassign and reconnect applications after loading. Loading a scene never starts audio. Save before exiting Studio.

When Studio is stopped, choose **Hydra** to observe a separately running local mixer. Use **Tools → Dashboards** and the code from **Settings → Remote**. Leave LAN Remote off. The observer accepts only local connections to the selected port. **Back to Studio** disconnects it and restores your mix. Hydra's own mute and solo behavior [differs from Studio](architecture.md#how-to-read-a-path).

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Shortcut works only in Studio | Check **Global**, assign every target and start the engine. Look for **Active** on the button. Resolve conflicts and select **Retry**. |
| No mute control in the tray | Verify exactly one assigned global button has a single input mute toggle. A bus mute, a fixed on/off value or a group of requests cannot identify that toggle. |
| Shortcut confirmation timed out | Studio stops if it cannot confirm a change in time. Check the input mute state and sends before starting again. |
| Application missing | Start playback and rescan. Select the audio-producing process. Elevated or protected streams may be unavailable. |
| Input meter moves, bus is quiet | Check assignments, strip mute, other solos, send level, bus fader and bus mute. The input meter precedes mute. |
| Device missing or busy | Check Windows microphone permissions, shared mode and stereo conversion. Rescan and review a replacement. A disconnected hardware channel stays silent. A session-wide error can still stop the mix. |
| Doubled playback or feedback | Stop with F8. Check original app playback, overlapping captures, speaker bleed and virtual cable paths before restarting. |
| Buffer resyncs | A clock gap can occur when playback pauses or a device falls behind. Check for persistent counts during continuous playback. The displayed buffer size is in frames, not a latency measurement. |
| Window fails to start | Verify the x64 WebView2 Runtime, then run the hidden test above. |

For a local, unsigned package with corresponding source, see [packaging](releasing.md#local-desktop-build). Please keep access codes, private labels, profiles and recordings out of reports.
