# Testing a mix without devices

The [Windows simulation](../tests/desktop/simulation_tests.cpp) checks the stereo samples that would leave each bus in three synthetic setups. No microphone, application audio, keyboard registration, WebView or virtual cable is required.

## Run locally

Use a Windows x64 developer shell with the [desktop build tools](desktop.md#build-and-launch). From the repository root, run

~~~powershell
cmake -S apps/windows -B .private/virtual-check -A x64 -DFW_DESKTOP=OFF
cmake --build .private/virtual-check --config Release --target fw_simulation_tests
ctest --test-dir .private/virtual-check -C Release -R '^simulation$' -V
~~~

The regular Windows CTest suite also runs this test. Each scenario prints the number of verified stereo output frames. For a separate throughput measurement, build and run the optional [mixer benchmark](../tests/desktop/mixer_bench.cpp).

~~~powershell
cmake --build .private/virtual-check --config Release --target fw_mixer_bench
.\.private\virtual-check\Release\fw_mixer_bench.exe
~~~

## Expected outputs

| Setup | Output | Included sources |
| --- | --- | --- |
| Interview | Monitor | Host, phone, tablet, OBS return, player |
| Interview | OBS | Host, phone, tablet, player |
| Interview | Phone | Host, tablet, player |
| Interview | Tablet | Host, phone, player |
| Game | Headphones | Game, party return, player |
| Game | Party | Mic 1, mic 2 |
| Game | Broadcast | Mic 1, mic 2, game, player |
| Meeting | Headphones | Presentation, remote participants, player |
| Meeting | Call | Mic 1, mic 2, presentation |

In the interview, the phone is input 2. Each guest receives a mix that omits their own return. No guest or OBS feed receives the OBS return.

## What is checked

1. The isolated bridge starts a memory probe. Mock registration callbacks supply a synthetic shortcut. The test passes its identifier and chord directly to the native key handler. A wrong identifier or modifier must have no effect.
2. The test takes a synchronized copy of the matrix queued for the probe and applies it to a separate instance of the production mixer. Five independent stereo sequences let it compare every sample against an expected sum for each bus. Packet sizes range from 64 to 1,024 frames.
3. The first rendered block after applying the mute must omit input 2 even before the simulated renderer replies. The player and all other inputs must keep their original routes. An old acknowledgement must leave the input closed. A fresh one permits new samples after pre-roll, without replaying a distinctive signal generated during mute.
4. After the shortcut is released on stop, the offline mixer exercises a single source interruption and recovery. It then feeds each source a distinct constant stereo level and runs the output clocks at roughly ±208 ppm for 40 simulated seconds. Every checked bus must retain the intended set of inputs with zero additional clock resets.

These checks cover the native key handler, bridge and mixer. They do not measure real keyboard latency, an OS shortcut conflict, WASAPI buffers, echo at a downstream device or the audio heard by a remote participant. Already queued hardware samples can still play after a mute. Verify actual destinations separately before a call.
