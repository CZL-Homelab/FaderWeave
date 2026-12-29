# Themes and appearance

[简体中文](themes.zh-CN.md) · [Quick panel](quick-panel.md) · [Phone control](remote.md) · [Roadmap](architecture.md#next-milestones)

**Source builds include four bases and a custom accent picker.** The published v0.9.0-dev preview predates this feature. Use Daylight while editing by a sunny window. For an evening game, switch Studio to Amber. Faders and mute stay where you left them.

![Theme picker concept. Four cards show the same meter and mute button. A dashed path marks the muted mic. Solid lines connect music through an equalizer to the program output.](images/themes-en.png)

*The image shows the design concept. The current picker previews colors on your actual interface and uses fixed sample readings on its cards. The state simulation buttons belong to the prototype.*

## Switching quickly

- In Studio or the browser mixer, open **Appearance** with the palette beside the language button. On a phone, look at the foot of the page, even before pairing. Click a card to apply. Reopen the picker to undo the last choice or restore the default. Theme undo is independent of mix undo.
- On the expanded [control pad](desktop.md#control-pad), open the palette at the top. Choose a card or **Use system** to give the pad its own theme, even with controls locked. Choose **Follow Studio** to return to Studio’s latest confirmed theme. **Undo** can restore the previous setting, including **Follow Studio**.
- Use the arrow keys on a card to preview and Enter to save. The preview stays in this window. Escape or a click outside cancels it and returns focus to the original control. If Studio changes while you preview on a pad that follows Studio, cancelling shows the newly confirmed theme. See [theme preview in VS Code](https://code.visualstudio.com/docs/configure/themes).
- Start with **Graphite** (the current dark look and upgrade default), **Daylight** (light), **Amber** (warm dark) and **High contrast** (strong borders and type). A separate **Use system** option maps light to Daylight and dark to Graphite. In Studio, the pad or the browser mixer, expand **Light and dark palettes** to preview each choice. Choose **Apply and follow system** to save both. Selecting **Use system** again fixes the current palette. Undo restores the pair. See [Ableton Live’s appearance settings](https://www.ableton.com/en/live-manual/12/first-steps/).

| Surface | What to remember |
| --- | --- |
| Studio | Restore the confirmed desktop preference before first paint. Recalling a mix scene leaves the theme alone. |
| Control pad and [quick panel](quick-panel.md) | Follow Studio by default, including system changes when Studio uses the system theme. A separate choice applies across all pad layouts and leaves Studio, pinning and lock unchanged. |
| Browser mixer and standalone demo | Start with Graphite. Storage depends on the browser profile and origin. You may need to choose again after changing ports or moving the HTML file. |
| Phone browser | Start with the device’s system preference. Save a separate choice. Switching themes requires no pairing and sends no control commands to the desktop. |

The [appearance script](../apps/console/theme.js) reads the saved preference during page load. It accepts four palette names, the system option and validated local accent settings. Unknown values fall back to the default. **Follow Studio** removes the pad’s preference (`fw.pad.theme`) and leaves Studio’s (`fw.theme`) untouched. If storage fails, the picker explains that the change applies only in this window. Undo remembers one choice until reload or a change to the same preference in another window.

## Custom accent

Open **Appearance → Custom accent** in Studio, the pad or the browser mixer. Choose a base, enter a name and type a six-digit hex value or use the color picker. Preview stays in the current window. Press Escape to cancel or choose **Apply** to save. Changing the base restores its original accent. The base still defines warnings, mute and meter zones.

**Export** downloads the validated palette alone. **Import** reads a local JSON file up to 1 KiB. If a host has no download UI, open **JSON** to copy the text or paste a palette and choose **Preview JSON**. Names may contain up to 24 characters, starting with a letter or number. Spaces, underscores and hyphens are allowed inside. Phones keep the built-in choices and have no import control.

```json
{"v":1,"name":"Iris","base":"graphite","accent":"#b799ff"}
```

Allowed bases are `graphite`, `daylight`, `amber` and `contrast`. The four fields above are required. Invalid files or insufficient contrast restore the confirmed appearance without replacing the saved preference.

## Make the mix readable in every theme

- Limit accent changes to interface details such as selection. Show a crossed mic with a mute label, dashed lines for blocked paths, a peak reading and warning for clipping, and a recording indicator with elapsed time. On disconnect, clear live readings and show **Offline**. A stale value or a zero could be mistaken for a live reading. Keep [cues beyond color](https://www.w3.org/WAI/WCAG22/Understanding/use-of-color.html) in custom themes too.
- Let Windows [forced colors](https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/forced-colors) take precedence and restore the saved choice when the mode ends. Use system colors for buttons, focus borders, icons and connections. Retain line patterns, keyboard access and reduced motion.
- Target [4.5:1 for ordinary text and 3:1 for large text](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html) and [3:1 for essential control boundaries and graphics](https://www.w3.org/WAI/WCAG22/Understanding/non-text-contrast.html). Test against adjacent backgrounds at rest, on selection, on hover and on focus. Preserve the pairing QR code’s own colors and quiet zone.

## Implementation status

1. **Built-in themes are connected.** [Shared palettes](../apps/console/themes.css) cover the [mixer](../apps/console/style.css), [Studio](../apps/studio/studio.css), [pad](../apps/studio/deck.css) and [phone](../apps/remote/phone.css), including routing, effect curves, meter zones and recording indicators. Like Studio, the browser meter displays incoming peaks directly. It skips animation between readings.
2. **System integration.** The selected pair follows changes to [prefers-color-scheme](https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-color-scheme) without polling. [WebView2 color preferences](https://learn.microsoft.com/en-us/microsoft-edge/webview2/reference/win32/icorewebview2profile) apply to views sharing a profile. Individual overrides stay in the view. Check [Windows title bars](https://learn.microsoft.com/en-us/windows/apps/desktop/modernize/ui/apply-windows-themes), menus, browser chrome and flashes of the wrong theme at startup separately.
3. **Custom accents are available.** The picker checks contrast on filled buttons, selected surfaces, text and tinted control outlines. Full overrides of warning colors, meter zones and component styles remain out of scope.

## How to verify

Run `npm run test:browser`, `npm run test:studio` and `npm run test:phone`. The [theme tests](../tests/themes.mjs) reuse isolated browser contexts and synthetic signals. With the pad locked, they check separate previews, switching back to Studio, undo and changes of light and dark mode during a preview. The mixer tests also check reloading a pair and rejecting unknown palette names. The two choices stay local and separate from exported accent JSON. The desktop suite also checks that switching themes during a simulated take sends no host commands and the recording clock continues updating. Browser checks cover exporting a file, previewing imports, malformed palettes, forced colors, local recovery and the offline demo. Check native download dialogs separately.

- Compare the same synthetic states in English and Simplified Chinese. Check narrow panels, keyboard cancellation, a system change during preview, forced colors, restart and invalid imports.
- Switch repeatedly during a synthetic mix. Require zero view reloads, audio graph rebuilds or extra network requests. Compare output samples, mute, gain, routing, shortcuts, recording continuity and pairing state. Measure idle CPU, memory and switch latency.
