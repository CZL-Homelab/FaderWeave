# Themes and appearance

[简体中文](themes.zh-CN.md) · [Quick panel](quick-panel.md) · [Phone control](remote.md) · [Roadmap](architecture.md#next-milestones)

**Proposal after 0.9. No release scheduled.** Use Daylight while editing by a sunny window. For an evening game, switch Studio to Amber and keep just the mic button in High contrast in a corner. Faders stay where you left them. Mute and recording stay in effect.

![Theme picker concept. Four cards show the same meter and mute button. A dashed path marks the muted mic. Solid lines connect music through an equalizer to the program output.](images/themes-en.png)

*Simulated data. The Normal, Overload and Offline buttons compare how each theme handles those states. During a mix, only the engine and connection report them.*

## Switching quickly

- Open **Appearance** from the toolbar or **Settings → Appearance**. Compare the same peak, meter and mute state on every card. Click once to apply. Keep **Undo** and **Restore default** within reach.
- While the picker has focus, preview with the arrow keys and save with Enter. Escape or a click outside cancels the preview. Preview in this window alone, update other windows on confirmation and return focus to the original control. See [theme preview in VS Code](https://code.visualstudio.com/docs/configure/themes).
- Start with **Graphite** (the current dark look and upgrade default), **Daylight** (light), **Amber** (warm dark) and **High contrast** (strong borders and type). A separate **Use system** option maps light to Daylight and dark to Graphite. Later, let people pick a favorite for each mode. See [Ableton Live’s appearance settings](https://www.ableton.com/en/live-manual/12/first-steps/).

| Surface | What to remember |
| --- | --- |
| Studio and control pad | Share the confirmed desktop preference. Restore it before first paint. Recalling a mix scene leaves the theme alone. |
| [Quick panel](quick-panel.md) | Inherit from Studio by default. Allow an independent theme and a way back to inheritance. Keep size, position, pin and lock unchanged. |
| Phone browser and future Android client | Start with the device’s system preference. Save choices on each device. Switching themes requires no pairing and sends no control commands to the desktop. |

## Make the mix readable in every theme

- Limit accent changes to interface details such as selection. Show a crossed mic with a mute label, dashed lines for blocked paths, a peak reading and warning for clipping, and a recording indicator with elapsed time. On disconnect, clear live readings and show **Offline**. A stale value or a zero could be mistaken for a live reading. Keep [cues beyond color](https://www.w3.org/WAI/WCAG22/Understanding/use-of-color.html) in custom themes too.
- Let Windows [forced colors](https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/forced-colors) take precedence and restore the saved choice when the mode ends. Use system colors for buttons, focus borders, icons and connections. Retain line patterns, keyboard access and reduced motion.
- Target [4.5:1 for ordinary text and 3:1 for large text](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html) and [3:1 for essential control boundaries and graphics](https://www.w3.org/WAI/WCAG22/Understanding/non-text-contrast.html). Test against adjacent backgrounds at rest, on selection, on hover and on focus. Preserve the pairing QR code’s own colors and quiet zone.

## Delivery order

1. **Built-in themes.** Extract shared CSS variables for surfaces, text, focus, routes, meter zones and alerts from the [mixer](../apps/console/style.css) and [Studio](../apps/studio/studio.css). Cover SVG, effect curves and recording indicators, then the [pad](../apps/studio/deck.css) and [phone](../apps/remote/phone.css). Include the assets in desktop and offline demo builds.
2. **System integration.** Listen for changes to [prefers-color-scheme](https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-color-scheme) without polling. [WebView2 color preferences](https://learn.microsoft.com/en-us/microsoft-edge/webview2/reference/win32/icorewebview2profile) apply to views sharing a profile. Keep individual window overrides in the view. Check [Windows title bars](https://learn.microsoft.com/en-us/windows/apps/desktop/modernize/ui/apply-windows-themes), menus, browser chrome and flashes of the wrong theme at startup separately.
3. **Customization.** Start with an accent picker. Later, support local preview, import and export of versioned JSON palettes. See how [OBS manages custom themes](https://obsproject.com/kb/themes-guide). Bound file and name lengths and allow only known color fields with literal values. Reject unknown versions, extra fields, insufficient contrast, scripts, styles and external resources. Keep the original until confirmed. On load failure, restore the last good choice or fall back to Graphite. Export theme data alone.

## How to verify

- Compare the same synthetic states in English and Simplified Chinese. Check narrow panels, keyboard cancellation, a system change during preview, forced colors, restart and invalid imports.
- Switch repeatedly during a synthetic mix. Require zero view reloads, audio graph rebuilds or extra network requests. Compare output samples, mute, gain, routing, shortcuts, recording continuity and pairing state. Measure idle CPU, memory and switch latency.
