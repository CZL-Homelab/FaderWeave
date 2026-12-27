# Changelog

User-visible changes are grouped by version. Preview builds can change before the first stable release.

## [0.1.0](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0) · Preview

### Added

- A bilingual mixer, routing graph, matrix and shared inspector for tracing signals through one mix.
- An offline simulation with three scenes, editable sends, mute and solo controls, undo and redo. An independent HTML file runs without Node.
- Read-only observation of Hydra Mixer v0.8.8 through its local Remote interface. Source tracking, scene-change warnings and stale-data clearing keep both views aligned.
- Optional read-only MCP tools for anonymous channel settings, routes and meters. Live requests use local IPC and receive authenticated, encrypted snapshots.
- Synthetic browser coverage and a Windows test peer for the upstream Remote server and DSP.

### Known limits

- No audio capture, playback or live mixer edits in FaderWeave. Hydra runs separately.
- A source description can be ambiguous. Verify physical routing and privacy at the receiver. Hardware and live-call validation are [still pending](docs/verification.md#hardware-checklist).
