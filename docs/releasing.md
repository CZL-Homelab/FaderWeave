# Shipping a preview

[Home](../README.md) · [Verification guide](verification.md) · [Changelog](../CHANGELOG.md)

The browser preview ships as a Windows source bundle with two launchers and a separate self-contained HTML demo. There is no hosted application, driver, installer or bundled Node runtime.

## Local desktop build

For the [Windows desktop app](desktop.md), run `.\scripts\package-desktop.ps1` in PowerShell 7 from a clean, reviewed checkout. The script checks the index, builds the app and runs the isolated WebView test. It writes an unsigned folder, a ZIP and its SHA-256 under `dist/desktop/`. The folder includes the executable, quick start, notices, licenses, commit metadata, a file manifest and the corresponding `Source.zip` from the same commit. Check the extracted files and run the isolated test on the extracted binary.

The browser workflow below only retains source and demo artifacts. Publishing a desktop executable requires a separate release decision, review of signing and driver compatibility, and verification of the corresponding source.

## Prepare a candidate

1. Update the version in `package.json`, `package-lock.json`, the MCP handshake, both READMEs, their download links and the changelog. Review the [upstream notices](../THIRD_PARTY_NOTICES.md).
2. Merge through a pull request. Verify the [Windows and minimum Node checks](https://github.com/CZL-Homelab/FaderWeave/actions/workflows/checks.yml), dependency review and code scanning on the candidate. Record native and hardware coverage separately.
3. Use the exact reviewed commit on `main`. In a clean Git checkout with Node 24, run the following commands. Windows provides `tar.exe`. A Unix packaging host needs `unzip`.

```sh
npm ci --ignore-scripts
npm run check
npm run test:browser
npm run package
```

The package script checks the index, rejects modified tracked files and builds from `git archive` plus a freshly generated demo. It verifies the archive inventory and the embedded HTML. The main-branch workflow stores a candidate for 14 days. It has no release write permission.

## Inspect the files

| File under `dist/` | Purpose |
| --- | --- |
| `FaderWeave-<version>-Windows.zip` | Both launchers, standalone demo, complete tracked source, build scripts and licenses |
| `FaderWeave-Demo.html` | Offline simulation with no Node or Hydra requirement |
| `SHA256SUMS.txt` | SHA-256 digests for the two downloads |

Extract the ZIP into a fresh directory. Check the launchers, run `npm test` there, rebuild the HTML with `node scripts/build-demo.mjs` and compare it to the supplied file. Confirm that screenshots use synthetic data. Review the file list for local profiles, credentials, binaries, exported upstream trees and captures. Test private access and shutdown with a synthetic peer.

## Publish deliberately

- Create a draft on GitHub with the exact `v<version>` tag and reviewed commit. Upload only the three verified files. Check asset names, digests and lengths before publishing.
- Mark previews as **pre-release**. Leave immutable releases off during the preview period. If replacing an attachment, update the checksums and document the reason and date in the release notes. Prefer a new version for code changes.
- Check the published tag, download links and hashes from an unauthenticated client. Link to the versioned page directly. The default latest-release link may exclude previews.
- Before the first stable release, complete the [hardware checklist](verification.md#hardware-checklist) and enable [immutable releases](https://docs.github.com/en/code-security/concepts/supply-chain-security/immutable-releases) before publishing the final draft. Published immutable assets cannot be replaced.

To compare a local download with the published list in PowerShell, run `Get-FileHash -Algorithm SHA256 -LiteralPath .\FaderWeave-Demo.html` and compare the entire hexadecimal digest. A checksum alone does not authenticate the publisher.
