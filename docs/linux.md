# Studio for Linux

[Home](../README.md) · [简体中文](linux.zh-CN.md) · [Signal path](architecture.md#platform-backends) · [Tests](verification.md#linux-checks)

An early version of Studio with PipeWire and Qt. It mixes up to 8 inputs × 8 outputs at 48 kHz, with the same mixer, effects, scenes and recorder as on Windows. Automated tests use virtual devices. Only a few desktops and devices have been tried by hand, so start with low headphone volume.

Open **Control pad → Panel** to [edit a layout](quick-panel.md) and lock its controls on Linux. Built-in pinning, compact mode and recovery from the tray are currently Windows-only.

## Packages

No Linux package has been released yet. [Build the packages yourself](#build-packages) or [build from source](#build). All need a 64-bit x86 computer with PipeWire 1.0 or later and WirePlumber.

| Package | Systems it is tested on | Install or run |
| --- | --- | --- |
| deb | Debian 13, Ubuntu 26.04 | `sudo apt install ./faderweave_*.deb` |
| rpm | Fedora 44 and 45 | `sudo dnf install ./faderweave-*.rpm` |
| AppImage | Ubuntu 24.04, Debian 13, Fedora 45 | `chmod +x FaderWeave-*.AppImage`, then open it |

Prefer the deb or rpm where it fits. It uses the Qt of your distribution, which also receives its security updates. The AppImage brings its own Qt and Chromium, so only a new AppImage updates them. It adds no launcher entry, so your desktop may not show or remember FaderWeave by name when you allow system shortcuts.

The packages are unsigned. Compare them with `SHA256SUMS.txt`.

## Build

You need PipeWire 1.0 or later with WirePlumber, Qt 6.8 or later with WebEngine, CMake 3.24, a C++20 compiler and Node 24. Node is a build tool only.

```sh
# Fedora
sudo dnf install gcc-c++ cmake nodejs pipewire-devel wireplumber qt6-qtwebengine-devel

# Debian or Ubuntu
sudo apt install g++ cmake nodejs libpipewire-0.3-dev pipewire wireplumber qt6-webengine-dev
```

```sh
cmake -S apps/linux -B .private/linux -DCMAKE_BUILD_TYPE=Release
cmake --build .private/linux --parallel
ctest --test-dir .private/linux --output-on-failure
.private/linux/faderweave
```

To add a launcher entry for your user, run `cmake --install .private/linux --prefix ~/.local`.

### Build packages

With Node 24 and Podman, run this from a clean Git checkout. It downloads the build systems, builds in containers and runs the hidden self-test on each system in the table. It does not install anything on your computer.

```sh
node scripts/package-linux.mjs            # all three
node scripts/package-linux.mjs deb        # or only one
```

The files appear in `dist/linux/`, together with the matching source and checksums.

## Use

Studio opens with audio stopped. Try **Silent test** first. For real audio, choose **Devices**, assign an input and a playback device, enable a send, then review and confirm **Start mix**. Press <kbd>F8</kbd> in either window to stop.

- **Applications** appear while they play. A program with several streams is listed once for each. Its original playback continues.
- **Virtual microphone.** Create or choose a virtual sink, send a bus to it and select its monitor in the chat app. Studio does not create virtual devices.
- **Minimized.** Mixing continues, and a tray icon offers stop, recording stop and exit. If exactly one global button toggles an input's mute, the tray menu can toggle it too. Closing the window exits. GNOME needs an extension to show tray icons. Ubuntu includes one.
- **System shortcuts.** Enable **Global** for a button in **Macros**. The first time you start a mix or silent test, your desktop asks whether to allow it and may let you choose another key. Studio shows the key from its own settings. Change the system-wide one in your desktop's shortcut settings. If a button says **Not enabled**, choose **Retry** or assign a key there. Shortcuts work only while a mix or test is running.
- **Sleep.** Audio stops before the computer sleeps and stays stopped until you start it.
- **Recording** creates a new WAV file in a local folder. Existing files and network drives are refused.

Studio opens only the devices you review. If one disappears, the mix stops. It never moves to another device or changes your system defaults.

Scenes are stored in `~/.local/share/FaderWeave`.

System shortcuts need a desktop with the GlobalShortcuts portal, such as KDE Plasma 6 or GNOME 48. Elsewhere the option is hidden and shortcuts work inside the Studio window. Install the deb or rpm, or run `cmake --install` as above, so that the desktop can show and remember FaderWeave by name.

## Not available yet

Phone control and the Hydra observer.
