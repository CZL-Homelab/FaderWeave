# Shipping a preview

[Home](../README.md) · [Verification guide](verification.md) · [Changelog](../CHANGELOG.md)

The [Windows desktop preview](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev) ships as an unsigned portable ZIP. The [v0.1.0 browser preview](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0) ships a source bundle and a self-contained HTML demo. Each has its own checksums.

## Local desktop build

For the [Windows desktop app](desktop.md), run `.\scripts\package-desktop.ps1` in PowerShell 7 from a clean, reviewed checkout. The script checks the index, builds the app and runs the isolated WebView test. It writes an unsigned folder, a ZIP and its SHA-256 under `dist/desktop/`. The folder includes the executable, quick start, notices, licenses, commit metadata, a file manifest and the corresponding `Source.zip` from the same commit. Check the extracted files and run the isolated test on the extracted binary.

The [build channel](desktop.md#build-identity) defaults to development. For a reviewed Windows preview use `.\scripts\package-desktop.ps1 -Channel preview`. Its filename includes `-preview` before `-x64-`. The script checks the executable’s version, channel and full revision before packaging. The desktop packager accepts only development and preview builds. A custom build stays separate from this distribution path.

For the desktop release, check `BUILD.txt` against the reviewed commit and copy the embedded `Source.zip` to a separate, versioned release asset. Generate a release-level `SHA256SUMS.txt` covering both ZIPs. The manifest inside the x64 ZIP covers the extracted files. Keep it inside the package.

The [v0.10.0-dev release](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev) uses [commit 622012bd](https://github.com/CZL-Homelab/FaderWeave/commit/622012bdfa2bfc31e78a6a9f74cdced1ed5e7db4) and these assets.

- `FaderWeave-0.10.0-dev-preview-x64-622012bd.zip`
- `FaderWeave-0.10.0-dev-source-622012bd.zip`
- `SHA256SUMS.txt`

Review signing status, source correspondence and hardware coverage before publishing any desktop build. Document the unsigned status and the [manual device setup](desktop.md#download-and-verify) in the release notes.

For changes affecting continuous use, summarize [performance and reliability evidence](verification.md#continuous-use-and-foreground-performance). Record the longest uninterrupted run, competing workload, resource changes, recovery results and coverage gaps. Keep simulated duration separate. Limit claims to tested configurations and include a rollback path for known regressions.

## Local Linux packages

From a clean, reviewed checkout, run `node scripts/package-linux.mjs` with Node 24 and Podman. It writes the deb, rpm, AppImage, matching source and `SHA256SUMS.txt` under `dist/linux/<version>-<commit>/`, after [testing each package in containers](verification.md#linux-packages). The packages are unsigned.

The AppImage contains Qt with Chromium and other libraries. Before publishing one, check [its notices](../THIRD_PARTY_NOTICES.md#qt-and-pipewire) and that the listed source is still available. Chromium receives frequent security fixes, so do not publish an AppImage with an outdated Qt. The versions and checksums of all downloaded tools are in the [Containerfile](../apps/linux/package/Containerfile).

## Prepare a browser candidate

1. Set the version in `package.json` and synchronize the two root versions in `package-lock.json`. The MCP handshake, native projects, Studio resources and package names derive from the manifest. CMake uses the numeric core, and Linux packages spell the development suffix `~dev`. Record the change in the changelog. Keep existing download links until replacement assets are published and verified. Review the [upstream notices](../THIRD_PARTY_NOTICES.md).
2. Merge through a pull request. Verify the [Windows and minimum Node checks](https://github.com/CZL-Homelab/FaderWeave/actions/workflows/checks.yml), dependency review and code scanning on the candidate. Record native and hardware coverage separately.
3. Use the exact reviewed commit on `main`. In a clean Git checkout with Node 24, run the following commands. Windows provides `tar.exe`. A Unix packaging host needs `unzip`.

```sh
npm ci --ignore-scripts
npm run check
npm run test:browser
npm run package
```

The package script checks the index, rejects modified tracked files and builds from `git archive` plus a freshly generated demo. It verifies the archive inventory and the embedded HTML. The main-branch workflow stores a candidate for 14 days. It has no release write permission.

## Inspect the browser files

| File under `dist/` | Purpose |
| --- | --- |
| `FaderWeave-<version>-Windows.zip` | Both launchers, standalone demo, complete tracked source, build scripts and licenses |
| `FaderWeave-Demo.html` | Offline simulation with no Node or Hydra requirement |
| `SHA256SUMS.txt` | SHA-256 digests for the two downloads |

Extract the ZIP into a fresh directory. Check the launchers, run `npm test` there, rebuild the HTML with `node scripts/build-demo.mjs` and compare it to the supplied file. Confirm that screenshots use synthetic data. Review the file list for local profiles, credentials, binaries, exported upstream trees and captures. Test private access and shutdown with a synthetic peer.

## Publish deliberately

- Create a draft on GitHub with the exact `v<version>` tag and reviewed commit. Upload the three verified files for the chosen package. Check asset names, digests and lengths before publishing.
- Mark previews as **pre-release**. Leave immutable releases off during the preview period. If replacing an attachment, update the checksums and document the reason and date in the release notes. Prefer a new version for code changes.
- Check the published tag, download links and hashes from an unauthenticated client. Link to the versioned page directly. The default latest-release link may exclude previews.
- Before the first stable release, complete the [hardware checklist](verification.md#hardware-checklist) and enable [immutable releases](https://docs.github.com/en/code-security/concepts/supply-chain-security/immutable-releases) before publishing the final draft. Published immutable assets cannot be replaced.

For the browser demo, run `Get-FileHash -Algorithm SHA256 -LiteralPath .\FaderWeave-Demo.html` in PowerShell and compare the entire hexadecimal digest with the v0.1.0 list. For the [desktop ZIP](desktop.md#download-and-verify), use its release's checksum list. A checksum alone does not authenticate the publisher.
