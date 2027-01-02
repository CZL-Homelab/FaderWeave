# P2 offline routing checks · 信号规模与安全边界

[Roadmap](sound-and-routing.md) · [中文路线图](sound-and-routing.zh-CN.md) · [Architecture](architecture.md) · [Multi-device controls](multi-device.md) · [Canvas](node-studio.md)

Studio still starts stopped, uses [8 inputs and 8 outputs](../packages/routes/studio.mjs), and records one post-limiter bus after local confirmation. The V1 preview and Windows player hints run in Studio. The offline experiments run under [tests](../tests/). They use public functions from Studio and synthetic data. Production does not import the models. No scene format, device authority, remote operation or audio program changes.

生产仍为 8 入 8 出，本地确认后一次只录一条限幅后总线。V1 修订对比与 Windows 媒体入口说明已接入 Studio。离线实验用合成数据检查来源、控制权限、路由和帧号。它们不会打开设备、访问媒体、写录音或启动监听服务。场景载入后仍须复核设备再启动。

## Formal main baseline · main 正式基线

The promotion at `main` commit `054bb316` (P2 R&D aggregates #124 and #127) is validated only by the offline R&D checks on this page. Production remains 8 inputs × 8 outputs and records one post-limiter bus after local confirmation. These checks use synthetic data, public interfaces and portable native tests; they do not open devices, capture real audio, write recordings, authorize remote operation or verify actual devices or receiving endpoints. This record excludes local build paths, private device details and model logs.

`main` 提交 `054bb316`（P2 R&D 批次 #124 与 #127）只按本页的离线 R&D 检查验证。生产仍为 8 入 8 出，本地确认后一次只录一条限幅后总线。检查使用合成数据、公开接口和可移植原生测试，不打开设备、不采集真实音频、不写录音、不授权远程操作，也不验证真实设备或接收端。此记录不包含本机构建路径、私有设备信息或模型日志。

## Reproduce · 复现

Use Node 24 from the checkout. The first command checks the existing interfaces together with the proposed constraints. The second measures only synthetic configuration work.

```sh
node --test --test-concurrency=1 tests/media.test.mjs tests/canvas-templates.test.mjs tests/template-library.test.mjs tests/template-revisions.test.mjs tests/studio-draft-boundaries.test.mjs tests/listeners.test.mjs tests/listener-routes.test.mjs tests/listener-paths.test.mjs tests/stem-clock.test.mjs tests/sparse-routing-capacity.test.mjs tests/sparse-routing-studio.test.mjs
node --expose-gc tests/sparse-routing.bench.mjs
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

## Listener delay R&D handoff · 听众延迟研发交接

Next native integration keeps the same explicit control responsibilities: one control owner advances `ObservedListenerDelaySession` through a typed listener scope with a fresh owner/plan `PlanReceipt`; every rejection consumes its control version, clears the receipt and fails closed only the target lane while the peer lane keeps its ticket and history. Unsupported graph (`invalidPlan`), plan clock (`unsupportedClock`), observed provenance/device shape (`observedMaskRefused`/`invalidConfigMask`) and compensation budget (`bankRejected` + structured `FitProblem`) stay distinct. Native `Mixer::apply` remains authoritative on any R&D failure, preserving native control and valid delay history. The device-free control-side adapter now lives in `apps/native/audio/listener_plan_scope.hpp` (header-only R&D, never linked into `fw_mix`, a host or a production bank); `tests/desktop/synthetic_listener_lane_scope.hpp` is only a test alias. Its `projectNativeAlignment(Matrix&, receipt, output, from, to, SyncBank*)` checks the current receipt/edge/owner/listener, an active matrix output and the native `maxSyncFrames` bound before touching one output; stale receipts, inactive outputs and invalid changes leave the original Matrix untouched. Read-only `metadataBudgetBytes` includes bounded control-side bindings, lane bank objects and approved plan snapshots; it remains a ring-plus-metadata bound, not RSS or an allocation/timing claim.

The production Matrix application path is already fixed and unchanged: `StudioBridge::decode()` validates shape, send gains, `syncMs` (integer 0..250) and `knownInterviewPlan()`; `StudioBridge::updateAudio()` calls `Session::apply()`, whose `prepareStorage()` rejects output delays above `maxSyncFrames` and owns the `SyncBank` allocation, `attachAlignment()` replaces any caller storage with session-owned storage, `pending.replace()` preserves DSP slots and coalesces reset flags, and the worker calls `Mixer::apply()` at a block boundary; `Mixer::renderBlock()` rejects an invalid `Alignment` and resets that destination. Integration must use those gates, keep listener R&D approval outside Studio requests/scenes/macros/remote, never pass R&D storage pointers into `Session::apply()`, and commit a projection only after all target checks pass. No Session, StudioBridge or effect path changes in this R&D stage; live host timing, storage handoff and real devices remain unverified.

后续原生接入维持明确职责：单一控制者通过带类型的听众 scope 与新 `PlanReceipt` 推进 `ObservedListenerDelaySession`；每次拒绝都消耗其控制版本、清除回执并只让目标 lane 失败关闭，peer lane 的票据与历史不变。不支持图（`invalidPlan`）、计划时钟（`unsupportedClock`）、观测来源/设备形状（`observedMaskRefused`/`invalidConfigMask`）与补偿预算（`bankRejected` 加结构化 `FitProblem`）保持不同失败码。研发失败时原生 `Mixer::apply` 继续负责，保留原生控制与有效延迟历史。无设备控制侧适配器现位于 `apps/native/audio/listener_plan_scope.hpp`（仅头文件研发代码，不链接 `fw_mix`、宿主或生产 bank）；`tests/desktop/synthetic_listener_lane_scope.hpp` 仅是测试别名。其 `projectNativeAlignment(Matrix&, receipt, output, from, to, SyncBank*)` 先核对当前回执/边/owner/听众、活动矩阵输出与原生 `maxSyncFrames` 上界，再只更新一个输出；旧回执、未激活输出和无效变更不修改原 Matrix。只读 `metadataBudgetBytes` 已计入有界的控制侧绑定、lane bank 对象与已批准计划快照；它仍是环加元数据上界，不是 RSS 或分配/耗时承诺。

生产 Matrix 应用入口保持固定且未改动：`StudioBridge::decode()` 校验形状、发送增益、`syncMs`（0..250 整数）与 `knownInterviewPlan()`；`StudioBridge::updateAudio()` 调用 `Session::apply()`，其 `prepareStorage()` 拒绝超过 `maxSyncFrames` 的输出延迟并持有 `SyncBank` 分配，`attachAlignment()` 用会话自有存储替换调用方指针，`pending.replace()` 保留 DSP 槽位并合并重置标志，工作线程在块边界调用 `Mixer::apply()`；`Mixer::renderBlock()` 拒绝无效 `Alignment` 并重置该输出。接入必须复用这些安全门，把听众研发批准留在 Studio 请求/场景/宏/远程控制之外，绝不可将研发存储指针传入 `Session::apply()`，并只在全部目标检查通过后提交投影。本研发阶段不修改 Session、StudioBridge 或效果路径；真实宿主时序、存储交接与设备仍待验证。
