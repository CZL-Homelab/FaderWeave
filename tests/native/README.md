# Optional Windows interoperability test

This test builds only a disposable **HydraTests** peer. It uses the [pinned Hydra Mixer v0.8.8](https://github.com/TicT4x/Hydra-Mixer/tree/8e4438a8e7773477827421d7fd02f50e1510835e) and JUCE sources. A normal FaderWeave session needs none of these build tools.

Use Windows x64, an AVX2-capable CPU, Visual Studio 2022 with the C++ desktop workload and a Windows 11 SDK, CMake 3.25 or newer, Git, tar, Node 24 and Chrome. Use a fresh checkout with a short path for this build. Run commands from the FaderWeave root in a Visual Studio developer PowerShell with CMake on PATH.

## Prepare an isolated export

The following example assumes an existing local Git clone of Hydra containing the pinned commit. Replace the first path with that clone. To obtain one, see [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer). The commands read the clone and export only build inputs under `.private`. The JUCE revision matches the upstream submodule.

```powershell
$source = 'C:/dev/Hydra-Mixer'
$hydra = '8e4438a8e7773477827421d7fd02f50e1510835e'
$juce = '91ad83ae34a81e0833b1a2b0866f54846370ae53'
if ((Test-Path .private/hydra) -or (Test-Path .private/build)) { throw 'Use a fresh test checkout.' }
New-Item -ItemType Directory -Path .private/hydra -Force | Out-Null
$archive = Join-Path (Get-Location) '.private/hydra.tar'
git -C $source archive --format=tar --output=$archive $hydra CMakeLists.txt src external resources plugin
if ($LASTEXITCODE) { throw 'Hydra export failed.' }
tar -xf $archive -C .private/hydra
if ($LASTEXITCODE) { throw 'Hydra extraction failed.' }
Invoke-WebRequest "https://codeload.github.com/juce-framework/JUCE/tar.gz/$juce" -OutFile .private/juce-source.tar.gz
$expected = '04F8D5055382582C757BE9DA069EA98338005F98248FACD9C2804435AC853E70'
if ((Get-FileHash .private/juce-source.tar.gz -Algorithm SHA256).Hash -ne $expected) { throw 'Check the JUCE archive.' }
New-Item -ItemType Directory -Path .private/hydra/external/JUCE -Force | Out-Null
tar -xf .private/juce-source.tar.gz --strip-components 1 -C .private/hydra/external/JUCE
if ($LASTEXITCODE) { throw 'JUCE extraction failed.' }
node tests/native/prepare.mjs
```

[prepare.mjs](prepare.mjs) edits the disposable export in place. It redirects the profile to the test working directory, removes the device scan, disables graph rebuilding, gives the fixture access to DSP functions and replaces the test entry point. It also skips the camera embedding step for this target. Run it once per fresh export. Keep all source exports and products local, including dependencies with separate terms. See [notices](../../THIRD_PARTY_NOTICES.md).

## Compile and verify

```powershell
$env:CMAKE_BUILD_PARALLEL_LEVEL = '1'
$env:CL = '/MP3 /utf-8'
cmake -S .private/hydra -B .private/build -G 'Visual Studio 17 2022' -A x64 -DHYDRA_FAST=ON -DOPUS_STATIC_RUNTIME=ON
if ($LASTEXITCODE) { throw 'Configure failed.' }
cmake --build .private/build --config Release --target HydraTests --parallel 1 -- /nr:false
if ($LASTEXITCODE) { throw 'Build failed.' }
node tests/native/run.mjs
```

[Probe.cpp](Probe.cpp) checks that no device type or master device is active. Two synthetic signals occupy separate stereo sides so that each path can be measured independently. It calls the upstream strip and bus processing functions for five blocks per combination of strip mute, solo, routing and bus mute. It verifies every sample of the settled block in all 16 combinations.

The peer then starts the upstream Remote server on loopback with an ephemeral code. [run.mjs](run.mjs) checks snapshots, parameter deltas, status and stereo meter frames across a rename, a move from input 2 to input 1, and a scene recall. Frame counts can vary. Look for `dspCases: 16` and true values for the scenario checks. The peer exits on purpose, so the final link phase can report a disconnect.

## Add the browser and an MCP client

```powershell
npm ci --ignore-scripts --no-audit --no-fund
npm install --prefix .private/sdk-check --ignore-scripts --no-audit --no-fund @modelcontextprotocol/sdk@1.32.3
node tests/native/interop.mjs
```

[interop.mjs](interop.mjs) runs an isolated browser and the official MCP client against the same observer. The fixture waits for a signal on its private stdin before changing stages. The observer's WebSocket stays read-only. Both readers must agree on the slot move and the subsequent change of source feeding V1. Both must lose the snapshot when the test peer closes.

Leave any existing opted-in MCP console in another checkout. This test needs exclusive creation of its own session file. See [session cleanup](../../docs/mcp.md#access-and-recovery) if the test was interrupted.
