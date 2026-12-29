# Studio for macOS

[Home](../README.md) · [简体中文](macos.zh-CN.md) · [Signal path](architecture.md#platform-backends) · [Tests](verification.md#macos-checks)

An early version of Studio with Core Audio and a native window. It mixes up to 8 inputs × 8 outputs at 48 kHz, with the same mixer, effects, scenes and recorder as on Windows. Automated tests use simulated devices. Real devices have hardly been tried, so start with low headphone volume.

Open **Control pad → Panel** to [edit a layout](quick-panel.md) and lock its controls on macOS. Built-in pinning, compact mode and recovery from the tray are currently Windows-only.

## Build

The macOS version is available as source only. You need macOS 14.2 or later, the Xcode command line tools, CMake 3.24 and Node 24. Node is a build tool only.

```sh
xcode-select --install
```

```sh
cmake -S apps/macos -B .private/macos -DCMAKE_BUILD_TYPE=Release
cmake --build .private/macos --parallel
ctest --test-dir .private/macos --output-on-failure
open .private/macos/FaderWeave.app
```

The build is signed for this Mac only. macOS may ask for permissions again after you rebuild it.

## Use

Studio opens with audio stopped. Try **Silent test** first. For real audio, choose **Devices**, assign an input and a playback device, enable a send, then review and confirm **Start mix**. Press <kbd>F8</kbd> or <kbd>⌘</kbd><kbd>.</kbd> in either window to stop. Most Mac keyboards need <kbd>fn</kbd> for F8.

- **Permissions.** macOS asks for the microphone when you first start a mix with one. It asks separately before FaderWeave can record apps or the sound of an output. If you refuse that one, macOS reports no error and those inputs stay silent. Change either under System Settings → Privacy & Security.
- **Applications** appear while they play. Their original playback continues.
- **Virtual microphone.** Send a bus to the playback side of an installed virtual audio device, then select its input in the chat app. Studio does not install one.
- **Minimized.** Mixing continues, and a menu bar icon offers stop, recording stop and quit. If exactly one global button toggles an input's mute, the menu can toggle it too. Closing the main window quits.
- **System shortcuts.** Enable **Global** for a button in **Macros**. They work only while a mix or silent test is running. A combination that another app holds exclusively is reported as unavailable.
- **Sleep.** Audio stops before the Mac sleeps and stays stopped until you start it.
- **Recording** creates a new WAV file on a local drive. Existing files and network drives are refused.

Studio opens only the devices you review. If one disappears, the mix stops. It never moves to another device or changes your system settings.

## Not available yet

Phone control and the Hydra observer.
