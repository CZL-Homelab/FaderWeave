# P2 offline routing checks · 信号规模与安全边界

[Roadmap](sound-and-routing.md) · [中文路线图](sound-and-routing.zh-CN.md) · [Architecture](architecture.md) · [Multi-device controls](multi-device.md) · [Canvas](node-studio.md)

Studio still starts stopped, uses [8 inputs and 8 outputs](../packages/routes/studio.mjs), and records one post-limiter bus after local confirmation. The V1 preview and Windows player hints run in Studio. The offline experiments run under [tests](../tests/). They use public functions from Studio and synthetic data. Production does not import the models. No scene format, device authority, remote operation or audio program changes.

生产仍为 8 入 8 出，本地确认后一次只录一条限幅后总线。V1 修订对比与 Windows 媒体入口说明已接入 Studio。离线实验用合成数据检查来源、控制权限、路由和帧号。它们不会打开设备、访问媒体、写录音或启动监听服务。场景载入后仍须复核设备再启动。

## Formal main baseline · main 正式基线

The formal `main` baseline is merge commit `609538094` (#134, promoting `develop` `68c8c865`; the independent post-merge check is still running). Production remains 8 inputs × 8 outputs and records one post-limiter bus after local confirmation. These checks use synthetic data, public interfaces and portable native tests; they do not open devices, capture real audio, write recordings, authorize remote operation or verify actual devices or receiving endpoints. This record excludes local build paths, private device details and model logs.

`main` 正式基线为合并提交 `609538094`（#134，将 `develop` `68c8c865` 晋升；独立合后核对仍在运行）。生产仍为 8 入 8 出，本地确认后一次只录一条限幅后总线。检查使用合成数据、公开接口和可移植原生测试，不打开设备、不采集真实音频、不写录音、不授权远程操作，也不验证真实设备或接收端。此记录不包含本机构建路径、私有设备信息或模型日志。

## Aggregate R&D candidate · 聚合离线候选

The aggregate candidate is based on `develop` at exact base `68c8c865`. It is an offline R&D integration, not a `main` promotion and not a production claim. The candidate adds only the frozen C test, D input sanitation and E single-owner listener fixes on top of the previously reviewed aggregate; later branches and B fresh-gate work are excluded. The frozen source candidates are superseded by this aggregate; merging them separately is not part of this record.

当前聚合候选以 `develop` 的 `68c8c865` 为精确基线，仅是离线 R&D 整合，不代表 `main` 晋升，也不构成生产声明。本候选只把冻结的 C 测试、D 输入清洗和 E 听众状态单属修复汇入此前已审聚合，不包含更晚分支或 B 新鲜度门控工作。旧候选由本聚合取代，本记录不包含分别合并旧候选。

| Area | Current contract | Portable test entry |
| --- | --- | --- |
| Sparse control versions | `SessionGate`, `BlockPublisher` and `MatrixShadowSession` reject `controlVersion` 0 as `stale_control` even on a fresh instance. Version 1 is the first accepted epoch. Stale/duplicate attempts fail closed before install or conversion, preserve the high-water mark and require a strictly newer recovery version. | [gate](../tests/desktop/sparse_session_gate_tests.cpp), [publisher](../tests/desktop/sparse_block_publisher_tests.cpp), [shadow session](../tests/desktop/sparse_matrix_shadow_session_tests.cpp) |
| Stem assembler rejection and quiesce | A complete interval rejected by the staging ring fails the assembler closed and drops the pending interval. A later `accept()` refused because staging is already draining/aborting also fails closed and records the same-ticket producer quiesce. That quiesce is recorded only while staging is still bound to this assembler's exact ticket and is an acknowledgement only: it does not request an abort or set/overwrite the first writer abort reason; the writer requests `overflow`/`interrupted` and completes the handshake. Two small deterministic two-thread cases use in-memory sinks and bounded barriers to check producer boundedness, ring-full overflow and the consumer-abort acknowledgement handshake. | [assembler](../tests/desktop/multitrack_assembler_tests.cpp), [writer](../tests/desktop/multitrack_writer_tests.cpp) |
| Denoise zero-range bypass | A denoise node with range 0 (`floor == 1`) is bit-exact bypass. Crossing the bypass boundary resets learned filters/statistics in bounded, allocation-free state; reopening learns from fresh history. One-sided stereo input keeps the silent side exactly zero. | [denoise boundary](../tests/desktop/native_denoise_boundary_tests.cpp), [fixed window](../tests/desktop/native_denoise_window_tests.cpp) |
| Engine input sanitation | Before the first node, direct `Engine::process` input is bounded: finite normal samples within ±65536 and 0 dB/transparent paths stay bit-exact, NaN/Inf map to zero and finite extremes clamp to ±65536 so state is not poisoned and later finite signal recovers; an empty rack still returns sanitized output for malformed input. | [denoise boundary](../tests/desktop/native_denoise_boundary_tests.cpp), [effects](../tests/desktop/effects_tests.cpp) |
| Listener duck triggers and single-owner state | Only the three fixed voice inputs (`HostMic`, `PhoneMic`, `TabletMic`) may be duck detector triggers. `ObsReturn` and `PlayerTrack` remain legal audio/routing sources but are masked from triggers, even when open/exclusion masks leave them observable. Open masks, listener exclusions and clock generation/reset rules remain in force. `ListenerClock` and `ListenerDelaySession` are non-copyable and non-movable; synthetic invalidation impulses check that an unverified return or unknown source binding advances the epoch without leaking the old pending delay tail into a fresh generation. | [listener provenance](../tests/desktop/listener_provenance_tests.cpp), [delay session](../tests/desktop/listener_delay_session_tests.cpp), [observed session](../tests/desktop/observed_listener_delay_session_tests.cpp), [listener paths](../tests/listener-paths.test.mjs) |
| Native/JS plan receipts and stem diagnostics | `Session` issues per-run accepted/applied plan serials and advances `applied` only after `Mixer::apply` completes. The bridge confirms only an exact run/revision/binding/serial receipt observed after polling, and invalidates it on safe/hold/hotkey/swap/port/terminal events. The JS query cache uses a bounded unique query sequence and re-judges live owner state on every read. Stem review/recheck and applied preflight/recheck are frozen read-only diagnostics with no posting, flushing, device access or recording authorization; both new modules ship in the desktop asset bundle. | [session](../tests/desktop/session_tests.cpp), [bridge](../tests/desktop/bridge_tests.cpp), [swap](../tests/desktop/swap_tests.cpp), [plan receipt](../tests/plan-receipt.test.mjs), [mount](../tests/plan-receipt-mount.test.mjs), [preflight](../tests/plan-receipt-stem-preflight.test.mjs), [query](../tests/plan-receipt-stem-preflight-query.test.mjs), [withdraw](../tests/plan-receipt-stem-preflight-withdraw.test.mjs), [stem owner](../tests/recorder-stem-owner.test.mjs), [stem review](../tests/stem-selection-review.test.mjs), [desktop assets](../tests/desktop-assets.test.mjs) |

## Reproduce · 复现

Use Node 24 from the checkout. The Node commands check the portable interfaces together with the proposed constraints; the sparse benchmark measures only synthetic configuration work. None of these commands opens a device, captures audio, writes a recording or starts a server.

```sh
node --test --test-concurrency=1 tests/media.test.mjs tests/canvas-templates.test.mjs tests/template-library.test.mjs tests/template-revisions.test.mjs tests/studio-draft-boundaries.test.mjs tests/listeners.test.mjs tests/listener-routes.test.mjs tests/listener-paths.test.mjs tests/stem-clock.test.mjs tests/sparse-routing-capacity.test.mjs tests/sparse-routing-studio.test.mjs
node --test --test-concurrency=1 tests/stem-selection-review.test.mjs tests/recorder-stem-owner.test.mjs tests/plan-receipt.test.mjs tests/plan-receipt-mount.test.mjs tests/plan-receipt-stem-preflight.test.mjs tests/plan-receipt-stem-preflight-query.test.mjs tests/plan-receipt-stem-preflight-withdraw.test.mjs tests/desktop-assets.test.mjs
node --expose-gc tests/sparse-routing.bench.mjs
```

The aggregate contract tests also compile directly as short, device-free native probes. They are the same entries registered in [the native CMake test list](../apps/native/CMakeLists.txt); no full application or desktop build is required.

```sh
out=${TMPDIR:-/tmp}/fw-p2-checks
mkdir -p "$out"
g++ -std=c++20 -Iapps/native tests/desktop/sparse_session_gate_tests.cpp -o "$out/sparse_session_gate" && "$out/sparse_session_gate"
g++ -std=c++20 -Iapps/native tests/desktop/sparse_block_publisher_tests.cpp -o "$out/sparse_block_publisher" && "$out/sparse_block_publisher"
g++ -std=c++20 -Iapps/native tests/desktop/sparse_matrix_shadow_session_tests.cpp -o "$out/sparse_matrix_shadow_session" && "$out/sparse_matrix_shadow_session"
g++ -std=c++20 -pthread -Iapps/native tests/desktop/multitrack_assembler_tests.cpp apps/native/audio/multitrack.cpp -o "$out/multitrack_assembler" && "$out/multitrack_assembler"
g++ -std=c++20 -pthread -Iapps/native tests/desktop/multitrack_writer_tests.cpp apps/native/audio/multitrack.cpp -o "$out/multitrack_writer" && "$out/multitrack_writer"
g++ -std=c++20 -Iapps/native tests/desktop/listener_provenance_tests.cpp -o "$out/listener_provenance" && "$out/listener_provenance"
g++ -std=c++20 -Iapps/native tests/desktop/listener_delay_session_tests.cpp -o "$out/listener_delay_session" && "$out/listener_delay_session"
g++ -std=c++20 -Iapps/native tests/desktop/observed_listener_delay_session_tests.cpp -o "$out/observed_listener_delay_session" && "$out/observed_listener_delay_session"
g++ -std=c++20 -Iapps/native tests/desktop/native_denoise_window_tests.cpp apps/native/audio/effects.cpp -o "$out/native_denoise_window" && "$out/native_denoise_window"
g++ -std=c++20 -Iapps/native tests/desktop/native_denoise_boundary_tests.cpp apps/native/audio/effects.cpp apps/native/audio/mixer.cpp apps/native/audio/ambience.cpp apps/native/audio/audition.cpp apps/native/audio/short_ir.cpp apps/native/audio/true_peak.cpp apps/native/audio/programme.cpp -o "$out/native_denoise_boundary" && "$out/native_denoise_boundary"
g++ -std=c++20 -O1 -pthread -Iapps/native tests/desktop/session_tests.cpp apps/native/audio/session.cpp apps/native/audio/recorder.cpp apps/native/audio/fingerprint.cpp apps/native/audio/mixer.cpp apps/native/audio/effects.cpp apps/native/audio/programme.cpp apps/native/audio/audition.cpp apps/native/audio/ambience.cpp apps/native/audio/short_ir.cpp apps/native/audio/true_peak.cpp -o "$out/session" && "$out/session"
g++ -std=c++20 -O1 -pthread -Iapps/native tests/desktop/bridge_tests.cpp apps/native/studio_bridge.cpp apps/native/holds.cpp apps/native/json.cpp apps/native/audition_bridge.cpp apps/native/audio/session.cpp apps/native/audio/recorder.cpp apps/native/audio/fingerprint.cpp apps/native/audio/mixer.cpp apps/native/audio/effects.cpp apps/native/audio/programme.cpp apps/native/audio/audition.cpp apps/native/audio/ambience.cpp apps/native/audio/short_ir.cpp apps/native/audio/true_peak.cpp -o "$out/bridge" && "$out/bridge"
g++ -std=c++20 -O1 -pthread -Iapps/native tests/desktop/swap_tests.cpp apps/native/studio_bridge.cpp apps/native/holds.cpp apps/native/json.cpp apps/native/audition_bridge.cpp apps/native/audio/session.cpp apps/native/audio/recorder.cpp apps/native/audio/fingerprint.cpp apps/native/audio/mixer.cpp apps/native/audio/effects.cpp apps/native/audio/programme.cpp apps/native/audio/audition.cpp apps/native/audio/ambience.cpp apps/native/audio/short_ir.cpp apps/native/audio/true_peak.cpp -o "$out/swap" && "$out/swap"
```

## What passes offline · 离线试验

| Area | Production baseline | Test boundary and next decision |
| --- | --- | --- |
| Identity and capacity | [Studio](../packages/routes/studio.mjs) compiles an ordered matrix. Rebinding clears affected routes. | [Sparse drafts](sparse-routing-prototype.md) separate display order and IDs. One proposal must fit the whole tier. A changed roster blocks route undo. Native admission limits and migration of existing scenes remain open. |
| Media | [One Windows player](media.md) accepts local files or direct HTTPS after review. Its worker owns decoding and a 16,384-frame queue. | The [read-only descriptor](../packages/routes/media-source.mjs) carries only the fixed player ID, kind and two capability flags. Both modes share one assignment. Local input checks precede approval. [Snapshots](../tests/studio-draft-boundaries.test.mjs) exclude source details and playback state from scenes, mix plans and the control view. Other hosts still need adapters. |
| Reusable effects | [Templates → Compare revisions](../apps/studio/template-dialog.mjs) reads two V1 snapshots from the [local library](../apps/studio/template-library.mjs). Limits remain 24 templates, 512 KiB total and 28 nodes and 34 links per section. | [Comparison](../apps/studio/template-revisions.mjs) matches sections by position and nodes by local ID. Names identify the chosen snapshots. It reports field changes and internal wires separately. Unknown formats fail. Independently renumbered nodes have no persistent correspondence. Placement is a separate action. |
| Monitoring and mix-minus | [Interview policy](../apps/studio/interview.mjs) recognizes five probe sources and four outputs. Each guest excludes self and the entire unverified OBS return. [Preview](listener-submix.md) is silent. | [Trace synthetic origins](../tests/listener-paths.test.mjs) through a private sum, delay and shared return. Rebuild the private branch after exclusions. Close a premixed return that cannot be separated. A new native renderer must also clear stale history and verify listener isolation before delivery. |
| Sidechains | [Music ducking](music-ducking.md) and [dynamic EQ](dynamic-eq.md) operate in the rehearsal B copy. | [The graph fixture](../tests/research/listener-paths.mjs) checks at most 16 nodes. Keys participate in dependency checks and never enter the audio sum. Meters have no output. Cycles anywhere, including through a detector, invalidate the proposal. Live ports, clock domains and detector resets need separate native tests. |
| Synchronized stems | [Recorder](../apps/native/audio/recorder.cpp) has one generation ticket, one writer and a [65,536-frame queue](../apps/native/audio/recorder.hpp). The WAV header carries no clock origin. | [A frame-count model](../tests/stem-clock.test.mjs) reserves the same interval for programme, host and guest. A muted stem keeps its length. The slowest acknowledgement limits space. A stale ticket cannot advance the next take. No audio, file handles, actual writer threads or permission UI are involved. |

## Failure cases · 失败与恢复

**Signal path → By listener** reads [the current matrix](../apps/studio/listener-routes.mjs) for one output. Only the fixed Interview policy identifies guest slots for exclusion. **信号链 → 按听众** 只读展示当前配置与演练隔离规则。真实设备、同名通道和普通测试槽位都不能证明听众身份，也不能保证实际回传安全。

- **改线与回退**　16、32、64、128 档均测试集中与轮转发送。每档检查最后一条发送无效时整批拒绝。撤销不覆盖后来执行的静音和停止。实际 8×8 方案逐发送核对左右增益与阻断原因。更大档位仍需测原生音频块耗时、内存上界和过载恢复。
- **媒体与效果**　场景只带既有播放器分配和可保存的调音设置。播放位置、链接和本地路径留在本机。将两份分组另存为不同名称，在「模板」选中基准，点击「对比修订」后选另一份。V1 只按分段顺序和段内 ID 对照，另行编号的节点可能错配。对比不写回、不升级、不放置，返回时保留目标选择。
- **监听与触发**　先确认可信的演练通道，再排除本人和来源不明的回传。含有这些来源的共享返回无法拆分时整路关闭。遍历四位听众与 32 种输入静音组合，对照现有触发掩码。结果只表示依赖关系，未验证真实收听。
- **分轨**　节目、主持和嘉宾共用从零开始的帧序号。第 480 帧关闭主持话筒，第 960 帧关闭节目总线，三个计数均可写至 1,024 帧。若一轨停留在零，已接收 65,536 帧后再来一帧，整批拒绝并标记失败。跳帧、重复、探针失效、写入失败和迟到回执均有回归。此处只模拟帧号和确认进度，不写 WAV。

## Before live integration · 接入条件

1. Measure native limits before increasing any capacity. Keep the previous valid plan on rejection. Preserve reviewed assignments, stop, hard mutes and history cleanup under load.
2. Establish per-listener clocks, explicit input provenance and reset rules before sharing processing or returning a signal. Test impulse alignment and release after mute. Check the receiving endpoint separately.
3. Require fresh, local foreground approval, track selection and a new destination for every take. Verify equal timestamps, partial failure and data recovery with disposable sinks before device trials. No macro, phone, scene or reconnect may arm recording or grant capture.

实机验收仍包括真实通话端、声学反馈、静音尾音、时钟漂移、设备拔插与长时运行。[手机控制](multi-device.zh-CN.md)不授权采集音频、监听或录音。触控板、混合 DPI 和屏读器另按[画布清单](canvas-verification.md)记录。
