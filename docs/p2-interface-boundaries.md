# P2 interface boundaries · P2 接口边界审计

[Home](../README.md) · [中文首页](../README.zh-CN.md) · [Roadmap](sound-and-routing.md) · [Architecture](architecture.md) · [Verification](verification.md)

**Status: audit and planning only.** This document adds no production code, no tests, no dependencies and no device, audio or network access. Every capability claim below was checked against the source and tests of this repository at `origin/develop` commit `9c35e2d`. The [sound-and-routing roadmap](sound-and-routing.md) P2 row asks for unified media sources, monitoring, reusable effects and synchronized multitrack, plus stable identities and sparse connections separated from the fixed matrix. This audit fixes the interface boundaries those capabilities must cross before any of them approaches the live mixer.

## 1. Scope and status · 范围与状态

- **Planning document.** Only this file is added. No production module, existing test, build script or limit is changed here.
- **Synthetic and offline.** All evidence cited is from synthetic signals, memory renderers, simulated backends or disposable in-memory files, per the [verification guide](verification.md). No real session, recording, driver or network audio host is touched.
- **Production scale is unchanged.** The live mixer keeps `limits = { inputs: 8, outputs: 8, scenes: 24 }` in [studio.mjs](../packages/routes/studio.mjs) and `maxInputs = 8, maxOutputs = 8` in [effects.hpp](../apps/native/audio/effects.hpp). Nothing in this document widens them, and no claim of 128 real audio channels is made anywhere.
- **Safety defaults are unchanged.** Studio still launches stopped, scenes still recall stopped, devices still open only after review, recording still needs local foreground approval, and the Hydra observer stays one-way. See [section 3](#3-dependencies-and-security-boundaries--依赖与安全边界).
- **The P2 sparse routing work is separate research.** A read-only prototype lives on branch `research/p2-sparse-routing-20261231` (three added files: `docs/sparse-routing-prototype.md`, `packages/routes/sparse-prototype.mjs`, `tests/sparse-routing-capacity.test.mjs`; the recently added constrained-host measurements are in the prototype document). Those three files do not exist on this branch, are not imported by any production module, and must not be merged as part of this audit. [Section 4(g)](#4g-sparse-connections-and-stable-identity--稀疏连接与稳定身份) describes how a future integration decision would meet them.
- **Evidence commands.** The six Node test files cited in [section 2](#2-capability-audit--现状能力审计) were re-run during this audit (35 tests, 0 failures, offline). Native CTest and browser checks are Windows-only and are cited as documented evidence, not re-run here.

**中文摘要**：本文档仅为规划与审计，不改生产代码、测试或任何上限；全部结论基于 `9c35e2d` 的真实源码与测试。生产仍为 8×8，安全默认不变；P2 稀疏路由原型在独立研究分支上，不合入、不引用为生产事实。

## 2. Capability audit · 现状能力审计

Method: each row was verified by reading the named source files and running or locating the named tests. "Gap" lists only items that are **not implemented**; items that are deliberately excluded by policy are noted as such.

| Domain | Current capability (files · symbols · limits) | Test evidence (commands) | Gap (not implemented) |
| --- | --- | --- | --- |
| Unified media source | One Windows player per input strip via target key `m:player`; [media.mjs](../apps/studio/media.mjs) `mediaUrl` (single direct HTTPS link, ≤2048 chars, no credentials, fragment, port or redirect) and `mountMedia`; [media.cpp](../apps/windows/audio/media.cpp) decodes WAV/MP3/FLAC to float32 stereo at the session rate; [media_io.cpp](../apps/windows/audio/media_io.cpp) enforces HTTPS, ≤2048-byte URL and a 60-second download deadline; [media.hpp](../apps/windows/audio/media.hpp) bounded 16,384-frame stereo queue, pump takes up to 2,048 frames per turn, ≤32 MiB ([media.md](media.md)) | `node --test tests/media.test.mjs` · `npm run test:studio -- --media-only` ([media_checks.mjs](../tests/desktop/media_checks.mjs)) · Windows CTest `media` ([media_tests.cpp](../tests/desktop/media_tests.cpp)) | No cross-platform player, no unified source descriptor, no identity beyond the slot, no failure taxonomy beyond phase strings (`idle`…`failed`); playback state is deliberately never restored |
| Audition and listener submix | Silent A/B on a private memory bus: [audition.mjs](../apps/studio/audition.mjs) `auditionPanel`, [submix.mjs](../apps/studio/submix.mjs) `programmeDraft` (per-listener banks; follow / offset −24…+12 dB / independent −60…+12 dB; lookahead protection only on A2), [programme.mjs](../apps/studio/programme.mjs) `programmeMeter`, [ambience.mjs](../apps/studio/ambience.mjs) `returns = ['room','echo','early']`; native [audition.hpp](../apps/native/audio/audition.hpp) `Comparison`/`Submix`/`render`, [true_peak.hpp](../apps/native/audio/true_peak.hpp) `TruePeakDetector`/`ProgrammeLimiter` (+240 frames when on, −1.30 dBTP target), [short_ir.hpp](../apps/native/audio/short_ir.hpp) `ShortConvolution` (fixed 64-reflection response); bridge [studio_bridge.cpp](../apps/native/studio_bridge.cpp) `decodeSubmix`/`decodeRoom`/`decodeEcho` validate every field and reject unknown or cross-path routes as `unsafe` | `node --test tests/listeners.test.mjs tests/control.test.mjs` · `node tests/desktop/browser.mjs --audition-only` ([audition_checks.mjs](../tests/desktop/audition_checks.mjs), [programme_checks.mjs](../tests/desktop/programme_checks.mjs)) · native `fw_audition_tests`, `fw_listener_tests`, `fw_true_peak_tests`, `fw_ambience_tests`, `fw_echo_tests`, `fw_short_ir_tests` | Comparison copies only; drafts are session-local and never reach the running mix, scenes or remote; actual remote-endpoint monitoring, nested groups and shared wet returns in the live mix remain open ([listener-submix.md](listener-submix.md)) |
| Reusable effects | [workflow.mjs](../packages/routes/workflow.mjs) `catalog` (28 node kinds: 27 signal processors plus `note`), 12 `presets` recipes (11 candidates plus an empty reset), `compileGraph`/`rackPlan` with ≤16 racks, ≤16 processors per path, ≤64 processors and ≤8 history buffers per mix, cycles and islands rejected; [canvas-templates.mjs](../apps/studio/canvas-templates.mjs) `validateTemplate` (`version: 1`, ≤28 nodes, ≤34 links, internal links only); [template-library.mjs](../apps/studio/template-library.mjs) 24 templates and 512 KiB in this browser profile, strict decode of untrusted storage | `node --test tests/workflow.test.mjs tests/canvas-templates.test.mjs tests/template-library.test.mjs` · `npm run test:studio` ([canvas_tools_checks.mjs](../tests/desktop/canvas_tools_checks.mjs)) | No template versioning beyond `version: 1`, no upgrade-diff preview, instantiated copies are detached (no live template link); compressor gain-reduction readout still planned |
| Synchronized multitrack | One post-limiter bus take at a time: [recorder.mjs](../apps/studio/recorder.mjs) `recorderTransport` (requires a bus rack tap, one busy take, rehearsal writes synthetic only, "never enters the mix, scene, undo stack or remote controller"); native [recorder.hpp](../apps/native/audio/recorder.hpp) `Recorder` with bounded `capacity = 65536`-frame queue, generation `Ticket`, `RecordPhase`/`RecordError`, PCM24 writer worker and RIFF repair | `node --test tests/workflow.test.mjs` (tap persistence test) · native `fw_recorder_tests`, Windows CTest `recorder_bridge` ([recorder_tests.cpp](../tests/desktop/recorder_tests.cpp), [recorder_bridge_tests.cpp](../tests/desktop/recorder_bridge_tests.cpp)) · [node-studio.md](node-studio.md) recording rules | No synchronized per-strip taps; the 9-output OBS plan in [multi-device.md](multi-device.md) exceeds the 8-output limit and needs independent recording branches, mute rules and consent first |
| Sidechain ducking | Trigger-only ducking inside the Interview B copy: [interview.hpp](../apps/native/audio/interview.hpp) `MusicDuck` (`DuckMode off/full/mid500`) reads allowed voice sends, applies one stereo-linked 2:1 gain above −36 dBFS with ≤12 dB cut, 10 ms attack and 180 ms release to the player send only; [voice_band.hpp](../apps/native/audio/voice_band.hpp) 500 Hz band for the dynamic-EQ mode; [interview.mjs](../apps/studio/interview.mjs) `musicDuckKeys` derives the trigger list from the effective matrix; UI sends only the on/off switch | `node --test tests/listeners.test.mjs` · native `fw_ducking_tests`, `fw_dynamic_eq_tests` · `node tests/desktop/browser.mjs --audition-only` | No free sidechain wiring, bus-return triggers or live-device sidechain ([music-ducking.md](music-ducking.md)); detector ports are not yet a canvas concept ([sound-and-routing.md](sound-and-routing.md)) |
| Mix-minus | Fixed rehearsal model: [interview.mjs](../apps/studio/interview.mjs) five sources, four buses, 20 edges, `exclude = [[],[4],[2,4],[3,4]]`, `listenerPolicy` fails closed on any shape deviation and `listenerVoices` masks excluded inputs; native `excludedInputs`/`isolated` re-check the effective send columns and quarantine the whole unverified OBS return even when the guest's own send is off | `node --test tests/control.test.mjs` (`Interview mix-minus excludes guest returns and never loops OBS`) · `node --test tests/listeners.test.mjs` · native `fw_listener_tests` (1,024 matrices per listener, 153,600 zero frames incl. tails) | Rehearsal probe only; display names never authorize; no general graph-walk exclusion for arbitrary mixes; shared effects containing a guest must be excluded or rebuilt, and receiver verification is pending ([node-studio.md](node-studio.md)) |
| Sparse routing and stable identity | Research branch only: monotonic never-reused channel ids, sparse edge map keyed `from>to`, tiers 16/32/64/128 with fan-in 8, edge budget `outputs × fanIn`, rollback depth 4/6/8/10, `RouteError` before any copy, deterministic `snapshot`/`restore`, started-stopped gates using the [mix.mjs](../packages/routes/mix.mjs) vocabulary; levels are configured send multipliers, never measurements | On branch `research/p2-sparse-routing-20261231`: `node --test tests/sparse-routing-capacity.test.mjs` (not present on this branch) | No audio, no console/canvas/scene integration, no tier migration, heuristic budgets, O(C²) validation cost, copy-on-write state; production stays fixed 8×8 |

### 2.1 Unified media source · 统一媒体源

Selecting the media input starts no decoder or download. Once approved, one worker owns the byte stream and the system decoder ([media.md](media.md)). `saveScene`/`loadScene` in [studio.mjs](../packages/routes/studio.mjs) persist only the player assignment and strip settings; [media.test.mjs](../tests/media.test.mjs) asserts the saved scene contains no URL or path fragment and that a scene cannot smuggle `m:player/path`. Pads, macros and phones cannot choose or play a file, and stopping the mix clears the source. What does not exist: a shared descriptor module the renderer and the native host both validate, an identity that survives slot reassignment, or a failure taxonomy finer than the seven phase strings.

**中文摘要**：Windows 播放器占用一路输入，仅 HTTPS 直链（≤32 MiB、60 秒、不跳转），场景只存接线不存路径/网址/播放状态。缺口：无跨平台统一源描述符、无稳定身份、失败分类过粗。

### 2.2 Audition and listener submix · 监听与听众子混音

The comparison always renders on a private memory bus from the five fixed synthetic sources: 500 ms warm-up, a 3-second (144,000-frame) window, one cancellable task, no new timers ([audition.md](audition.md)). Guest previews exclude the listener's own voice and the unverified OBS return before any effect is recomputed; the bridge refuses requests carrying extra paths, cross-bus connections or unsupported sidechains with `unsafe` ([studio_bridge.cpp](../apps/native/studio_bridge.cpp)). Lookahead protection adds 240 frames on B only and is refused when the estimate exceeds −1 dBTP ([programme-submix.md](programme-submix.md)). Each listener keeps at most five level settings; drafts die with the session.

**中文摘要**：同响度 A/B 与听众子混音只在无声内存副本上计算，排除名单由有效矩阵决定、界面不可改写；未知路由一律拒绝。缺口：真实远端返听未验、草稿不持久、不作用于运行混音。

### 2.3 Reusable effects · 可复用效果

Templates store `{version, name, graph}` only; capture copies intrinsic parameters, normalizes coordinates and fresh ids, and rejects terminals, duplicates and external wires ([canvas-templates.test.mjs](../tests/canvas-templates.test.mjs)). The library decodes untrusted storage strictly and preserves old data on overflow ([template-library.test.mjs](../tests/template-library.test.mjs)). Compilation to the native bridge keeps notes, positions and recorder nodes out of the DSP plan ([workflow.test.mjs](../tests/workflow.test.mjs)). What is missing for P2: a versioned upgrade path with a diff preview, and any notion of a template that stays linked to its source.

**中文摘要**：模板已有 version 字段、严格校验与 24 个/512 KiB 上限，副本展开后与原模板脱离。缺口：版本升级差异预览、模板与副本的关联语义。

### 2.4 Synchronized multitrack · 同步分轨

Recording takes the post-limiter samples of one approved bus after a local file confirmation; the native writer drains a bounded 65,536-frame queue, ends the take when full, and repairs RIFF lengths ([recorder.hpp](../apps/native/audio/recorder.hpp), [architecture.md](architecture.md)). The transport never enters scenes, undo, macros or remote control. The [multi-device interview plan](multi-device.md) needs nine paths (four buses plus five independent outputs) against the current eight-output limit, so multitrack first needs a contract: per-tap mute rules, equal lengths, timestamps, explicit arming and consent — not a wider matrix.

**中文摘要**：现状为单总线限幅后录音，队列有界、失败即收尾。多轨（OBS 2–6 轨方案共 9 路超 8 路上限）必须先定义静音规则、同意与臂控契约，而不是先扩上限。

### 2.5 Sidechain · 侧链

The detector path is strictly one-way: voices are read once, wet returns never trigger ducking, and a closed key clears that source's detector history while the remaining gain releases smoothly ([music-ducking.md](music-ducking.md), [interview.hpp](../apps/native/audio/interview.hpp)). Controller cost is bounded (2,224 bytes measured with ducking plus dynamic EQ, against a 2.5 KiB budget). What is not open: arbitrary sidechain cables on the canvas, bus returns as triggers, external trigger sources, or live-device processing ([sound-and-routing.md](sound-and-routing.md) keeps free sidechain ports and shared auxiliary returns on the roadmap).

**中文摘要**：侧链目前只触发、不混入，闭麦清史，预算有界。缺口：画布上的自由侧链端口、共享辅助返回与外部触发源。

### 2.6 Mix-minus · mix-minus 可达性

`listenerPolicy` is the fail-closed reference: it accepts only the exact probe shape (five inputs, four buses, twenty edges, field allowlists) and computes exclusion bitmaps from slot identity, never from display names. The native `isolated()` check re-validates the effective send columns before any preview state is accepted, so a held key or a reopened send cannot leak the guest's own voice. The [listener tests](../tests/listeners.test.mjs) prove 153,600 zero frames including tails for each guest. Generalization to arbitrary mixes — including indirect returns through groups, delays and shared effects — does not exist yet.

**中文摘要**：mix-minus 由固定演练模型加原生有效列复核实现，排除本人直达与未核实回传，含尾音全零已验证。缺口：任意混音的图遍历排除与共享效果重建/关闭策略。

### 2.7 Sparse routing and stable identity · 稀疏路由与稳定身份

The research prototype answers the capacity question in isolation: identity survives reorder, rename and rebind; retired ids are never reused; over-budget requests are refused with `RouteError` before any copy; snapshots are deterministic; stop removes nothing. Its budget table (fan-in 8, edge budget `outputs × fanIn`, rollback 4/6/8/10 at tiers 16/32/64/128) and its known gaps (no audio, no integration, O(C²) validation) are documented in `docs/sparse-routing-prototype.md` on that branch. Production identity today is the slot: `in2`, `bus.B1`, `A`/`H` codes — a rename or move follows only when the source description stays unique ([architecture.md](architecture.md)).

**中文摘要**：稀疏原型在独立分支验证了稳定身份、预算拒绝与确定性快照，纯合成、无音频、未接生产。生产身份仍是槽位；衔接设计见第 4(g) 节。

## 3. Dependencies and security boundaries · 依赖与安全边界

These boundaries are existing policy, not proposals. Any P2 interface must inherit all of them.

- **No runtime npm dependencies.** The runtime stays standalone and the demo works offline; `playwright-core` is a dev-only dependency for browser checks ([package.json](../package.json), [AGENTS.md](../AGENTS.md)).
- **Layer split.** The renderer reaches its host only through [host.mjs](../apps/studio/host.mjs); the portable core in [apps/native](../apps/native/) includes no system header; each platform implements the small [Backend](../apps/native/audio/backend.hpp); [StudioBridge](../apps/native/studio_bridge.hpp) owns the session and validates every renderer request with the strict bounded reader in [json.cpp](../apps/native/json.cpp). A hook left out means the feature reports unavailable.
- **Mute and stop under load.** The audio path only does bounded work; mute, routing and stop stay responsive; a hidden view stops painting without silencing a running mix; every queue names its owner, limit and cleanup ([principles.md](principles.md), [runtime-audit.md](runtime-audit.md)).
- **Scenes never carry transport state.** `saveScene`/`loadScene` strip transient targets and persist no file paths, URLs, playback position, recording arming or pairing data; the media test above proves it for the player. A saved scene cannot start streams or devices.
- **Recording is local, confirmed and single-bus.** Only the local foreground can create a new WAV after choosing a destination; no graph, preset, macro, phone, scene or reconnect can authorize or restore a take ([node-studio.md](node-studio.md), [desktop.md](desktop.md)).
- **Phone, pad, macro and Hydra stay bounded.** The optional phone companion is a separate opt-in HTTPS service with per-channel grants, `seq`/`run`/`revision` checks and no capture, recording or topology commands ([control-api.md](control-api.md)); the pad adjusts only mute and gain on assigned channels of the current run; macros skip unsupported buttons as a unit and never execute initialization; both Hydra observers send only `hello` and a meter subscription, and a slot number or display name cannot authorize a change ([architecture.md](architecture.md), [mcp.md](mcp.md)).
- **Untrusted data stays untrusted.** Voicemeeter XML, macro requests and template storage are decoded with strict field allowlists and rejected whole on any deviation; fixtures are synthetic and nothing publishes presets, device names or personal shortcut maps.
- **Devices open only after review.** Studio launches stopped and stays stopped after scene recall and import; device assignment needs explicit review; a live hardware swap needs local foreground review plus a single-use 30-second ticket; phones, pads, shortcuts, macros, observers and scenes have no swap command.
- **Observers stay local.** The browser observer service listens on IPv4 loopback only; the MCP reader uses local IPC, is off by default, and answers only redacted read-only queries.

**中文摘要**：无 npm 运行时依赖；宿主/渲染器/原生桥分工固定；场景不存路径、URL 与传输状态；录音仅本机前台确认、单总线；手机/副屏/宏/Hydra 各有独立且更窄的权限；XML 与宏按不可数据处理；未复核不得开设备。P2 任何新接口都必须整体继承这些边界。

## 4. Proposed interface boundaries · 建议的接口边界（仅设计，未实现）

Each item states ownership and invariants, which fields may cross which boundary, the budget it must keep, and its failure and cleanup path. None of these interfaces exists today; the section deliberately proposes boundaries, not code.

### 4(a) Unified media source descriptor · 统一媒体源描述符

- **Ownership.** One pure module under `packages/routes` defines the descriptor; each host implements an adapter. The player keeps occupying exactly one input strip and feeding any number of buses.
- **Invariants.** The descriptor carries only kind, a stable local identity and capability flags. Paths, URLs and transport state live only inside the host worker for the current run. Selecting a source starts no decoder and no download. An unknown or malformed descriptor fails closed: the input stays empty and silent; nothing is substituted.
- **Data boundaries.** Into a scene: only the assignment (target key) and existing strip settings (gain, mute, processing). Into remote control: nothing — pads, macros and phones cannot choose or play a file. Never anywhere: file paths, URLs, credentials, playlist state, download or playback position.
- **Budget.** Keep the measured envelope: one worker per assigned player, the bounded 16,384-frame stereo queue, the 2,048-frame pump turn, 32 MiB and 60 seconds for network files, cancellation checked at most every 50 ms. No player assigned means no queue, timer or worker.
- **Failure and cleanup.** Download or decode failure sets the failed phase, clears affected effect history and keeps the rest of the mix running. Stopping playback closes the path on the pump and requests cancellation; shutdown releases the WASAPI streams before joining the decoder; a stalled filesystem or codec delays cleanup on a best-effort basis and must be reported.

**中文摘要**：描述符只含类型、稳定身份与能力位；路径/URL/播放状态只存在于宿主工作器内存。场景只存接线，遥控完全不可选源。预算沿用现有队列与下载限制；失败关闭、清历史、不影响其余混音。

### 4(b) Listener and monitor submix · 听众/监听子混音

- **Ownership.** The JS policy module owns the exclusion contract; the native comparison owns rendering; each host owns delivery. Drafts are session-local per listener.
- **Invariants.** Follow, offset and independent modes alter only the B comparison copy; the original matrix is never rewritten. Exclusions derive from the effective matrix, never from display names. Protection adds its declared delay on B only and is refused when the pre-match estimate exceeds the true-peak target. An unknown route, cross-bus connection or unsupported sidechain is rejected as `unsafe`, never approximated.
- **Data boundaries.** Into a scene: nothing — drafts are discarded on stop or when the comparison closes. Into remote control: nothing new. Never: listener drafts in scenes, macros or remote; any claim that a preview proves delivery at a real receiver.
- **Budget.** Keep the measured envelope: at most five level settings per listener, one cancellable task, no new resident thread or timer; limiter state 2,512 bytes, shared detector table 512 bytes, meter 129,008 bytes, B reserve at most 240 frames.
- **Failure and cleanup.** Any mix or parameter edit invalidates old results; switching listeners clears the previous result immediately; a task in exit checks cancellation at block boundaries; stop discards all drafts.

**中文摘要**：跟随/偏移/独立只改 B 副本；排除由有效矩阵决定；未知路由拒绝而不近似。草稿不进场景与遥控；预算沿用现有单任务与内存上限；编辑即失效、停止即清空。

### 4(c) Reusable effect templates · 可复用效果模板

- **Ownership.** The template module owns validation and versioning; the library owns storage; the canvas owns expansion.
- **Invariants.** Every template carries an explicit version from day one (today `version: 1`). Instantiation expands a detached copy with fresh ids and normalizes coordinates; the template and the copy stay independent after placement. A template never references devices, recording taps or external connections. An upgrade preview diffs old and new fields without applying anything; applying is a separate, reviewed act.
- **Data boundaries.** Into a scene: only the expanded graph in the existing rack format. Into remote control: nothing. Never: template references to live devices, recorder nodes, URLs or file paths.
- **Budget.** Keep 24 templates and 512 KiB per profile; per template at most 28 nodes and 34 links; expanded copies count against the existing 16-processors-per-path and 64-per-mix limits and the 8-history-buffer cap.
- **Failure and cleanup.** An invalid insert is atomic — no partial mutation of the graph or the library. Malformed or oversized storage is rejected whole without overwriting old data; write failures propagate and leave the previous library intact.

**中文摘要**：模板自带版本、校验严格、副本展开后脱离；升级只出差异预览，不自动应用。展开后仍受每路径 16、每混音 64 与 8 历史槽限制；失败原子、旧数据不被覆盖。

### 4(d) Synchronized multitrack and sampling · 同步分轨/多轨取样

- **Ownership.** The native recorder core owns the queue and writer; the transport UI owns consent; a future tap contract owns per-source rules.
- **Invariants (current state, to be preserved).** One post-limiter bus per take; taps honor source and bus mutes; consent, a local destination, explicit arming and a separate start are required; arming, paths and transport state are never restored from a scene, macro, remote command or reconnect; a full queue ends the take and flags an incomplete take while other playback keeps running.
- **The contract to design before any multitrack.** Per-tap mute and consent rules; equal track lengths and timestamp alignment; the 9-path OBS plan must not widen the 8×8 production limit — capacity growth follows the measured tier route of [section 4(g)](#4g-sparse-connections-and-stable-identity--稀疏连接与稳定身份), if ever.
- **Data boundaries.** Into a scene: nothing about recording. Into remote control: no recording commands. Never: file paths in scenes, auto re-arm, or recording authorized from phone, macro, pad or graph.
- **Budget.** Keep the bounded single-producer queue (65,536 frames), one writer worker and the generation token. Any multitrack budget must be set per tier from measurements before implementation, never by assumption.
- **Failure and cleanup.** A write error may close the queue while the producer still owns it; stop lets the writer drain; storage cancellation is best effort; recoverable data is finalized and the failure is visible.

**中文摘要**：现状单总线、限幅后、需本机确认；多轨先定契约（静音规则、等长、时间戳、同意、臂控），不先扩上限。场景与遥控永不携带录音状态；队列与写入器预算不变，多轨预算须实测后按档设定。

### 4(e) Sidechain trigger ports · 侧链触发端口

- **Ownership.** The native detector owns trigger analysis today; the future canvas port model must separate audio, sidechain and meter ports as [node-studio.md](node-studio.md) already proposes.
- **Invariants.** A trigger port carries control information only and is never mixed into the audio sum. The detector reads allowed sends after fader, pan and send effects, and applies gain only to its designated target send. Closing a key clears that source's detector history; the remaining gain releases smoothly. Wet returns never re-trigger. No lookahead unless it is declared and compensated.
- **Data boundaries.** Into a scene: port wiring as ordinary graph data in the existing rack format. Into remote control: nothing. Never: trigger audio in the output sum, unverified routes as triggers, or sidechain settings exposed to macros or phones.
- **Budget.** Keep the measured controller envelope (2,224 bytes with ducking plus dynamic EQ against the 2.5 KiB budget), no resident thread, timer or queue, and per-block work bounded by 480 frames.
- **Failure and cleanup.** Mute, disconnect or an unknown route clears history and refuses the state; re-arm always starts from a clean detector.

**中文摘要**：触发端口只传控制、不混音；读数取自有效发送、只作用于指定目标；闭麦清史、平滑释放、湿声不再触发。预算沿用 2.5 KiB 控制器上限；未知路由拒绝、重开从干净状态开始。

### 4(f) Mix-minus reachability · mix-minus 可达性

- **Ownership.** The rehearsal policy owns the fixed model; the native `isolated()` check re-validates the effective columns; a future general exclusion would own graph walking over arbitrary mixes.
- **Invariants.** Exclude the listener's own direct and indirect signal — through groups, delays, external processing and the unverified return — by quarantining the entire unverified return, not just the direct send. When a shared effect contains the guest, exclude or rebuild it; otherwise close that wet path and say why. A configured exclusion is never proof of sound at the receiver; delivery is verified at the receiver separately.
- **Data boundaries.** Into a scene: nothing — the rehearsal probe is excluded from saved scenes. Into remote control: nothing. Never: display names as identity, interface-editable exclusion lists, or substituting synthetic readings for missing data.
- **Budget.** Keep the fixed 5-source, 4-bus, 20-edge model; exclusion bitmaps are recomputed from the effective matrix per request, with no resident state.
- **Failure and cleanup.** An unknown intermediate bus refuses the preview; stale receipts are invalid; stop clears all preview state and re-rehearsal starts clean.

**中文摘要**：排除必须覆盖直达与间接（编组、延迟、外部处理、未核实回传整体隔离）；共享效果含本人时重建或关闭该路湿声并说明原因。演练探针不进场景；遥控不可见；接收端声音另行验证。

### 4(g) Sparse connections and stable identity · 稀疏连接与稳定身份

- **Ownership.** The research prototype stays isolated on its branch; any integration decision is a separate reviewed task with its own measurements.
- **Invariants.** Stable ids never restart and are never reused; reorder, rename and rebind stay orthogonal to identity. Budgets are declared per tier before dense growth; over-budget requests are refused before any copy. Stop removes nothing; snapshots are deterministic; a restored record is validated whole.
- **Data boundaries.** A future scene migration maps slot ids to stable ids without carrying device-like targets, paths or URLs. Levels remain configured send multipliers and never become measurements or delivery claims.
- **Budget.** Adopt the prototype table only as a research baseline: tiers 16/32/64/128, fan-in 8, edge budget `outputs × fanIn`, rollback depth 4/6/8/10. Production remains fixed 8×8 until a measured tier is accepted through the roadmap's capacity gate.
- **Failure and cleanup.** Retired ids are never reused; a failed or over-budget mutation leaves the previous state byte-for-byte intact; rollback is bounded and explicit.

**中文摘要**：原型保持独立；未来整合需单独评审与实测。稳定身份永不复用、预算先行、停止不清配置、快照确定性。生产 8×8 在通过容量门槛前不变。

## 5. Minimal offline increments · 最小离线可验增量（按顺序）

All increments are proposals for future work; the test files named below do not exist yet and are added by their increment. Every increment is pure and synthetic, runs offline under Node 24, and shares these **non-goals**: no real audio, recording, devices or external network libraries; no widening of production limits; no WebRTC or Opus library; no change to existing tests.

| # | Increment | Proposed offline command | Acceptance criteria |
| --- | --- | --- | --- |
| 1 | Media descriptor schema and scene-leak regression: a pure validator for the 4(a) descriptor plus a round-trip test proving scenes, macros and remote payloads carry no path, URL or transport field | `node --test tests/media-boundaries.test.mjs` (new file) | Descriptor rejects credentials, local paths, other protocols and unknown kinds; `saveScene`/`loadScene` round-trip contains none of the forbidden fields; selecting a source starts no worker (asserted by absence of side effects in the synthetic harness) |
| 2 | Template versioning and upgrade-diff preview: version field handling, a pure diff function and atomic instantiation for 4(c) | `node --test tests/template-upgrade.test.mjs` (new file) | A v1 template upgrades to a new version only through an explicit preview; diff lists added, removed and changed fields; invalid or oversized inserts leave graph and library untouched |
| 3 | Listener submix contract fixtures: rejection and isolation cases for 4(b) expressed as synthetic bridge-level records | `node --test tests/submix-contracts.test.mjs` (new file); optionally `node tests/desktop/browser.mjs --audition-only` | Cross-bus, unknown-route and over-budget requests are refused as `unsafe`; protection delay appears on B only; drafts never appear in scene, macro or remote projections; one listener's draft cannot affect another's |
| 4 | Sidechain port model in the compiler: audio/sidechain/meter port kinds, cycle detection including sidechains, and a trigger-only invariant in the compiled plan for 4(e) | `node --test tests/sidechain-ports.test.mjs` (new file) | A sidechain edge appears in the graph data but never in the audio sum; cycles through sidechains are rejected; compiled plans carry no trigger-audio destination |
| 5 | Mix-minus reachability on synthetic graphs: walk the graph of a synthetic mix and prove direct and indirect self-returns are excluded, including through a shared effect that must be rebuilt or closed for 4(f) | `node --test tests/mixminus-reachability.test.mjs` (new file) | For each guest, every enabled path containing that guest is either excluded, rebuilt without the guest, or closed with a reason; the rehearsal probe shape is accepted unchanged and any deviation fails closed |
| 6 | Multitrack tap contract in memory: tap descriptors, mute rules, consent state machine and equal-length accounting using the disposable in-memory writer pattern | `node --test tests/multitrack-contract.test.mjs` (new file) | Taps honor source and bus mutes; no take can start without explicit arming in the current run; arming never survives a scene load or stop; overflow ends the take and flags it without touching other playback |
| 7 | Sparse-identity bridge review: map the research prototype's snapshot shape onto scene v1 fields on paper and in a synthetic conversion test, without importing the prototype into production | `node --test tests/sparse-identity-bridge.test.mjs` (new file) | The conversion is total and deterministic; no device-like target, path or URL survives it; retired ids are never reused; production `limits` and `maxInputs`/`maxOutputs` are asserted unchanged in the same test |

Ordering rationale: data contracts first (1–3), then signal-adjacent models (4–5), then the recording contract (6), and finally the research handoff review (7). Each increment ends with `node scripts/check.mjs` clean and the full `npm test` suite passing unchanged.

**中文摘要**：七个增量全部纯合成、Node 离线可验，按“数据契约 → 信号相邻模型 → 录音契约 → 研究衔接评审”排序；每项给出新测试文件、验收条件，并共同声明非目标：不接真实音频/录音/设备/外部网络库、不扩生产上限、不引入 WebRTC/Opus。

## 6. Deferred · 暂缓项

Listed separately so no reader mistakes them for covered scope. Each needs isolated hardware, real sessions or endurance environments and explicit authorization; none belongs in routine CI or in this audit.

- **Physical touchpads and mixed-DPI input** — gesture acceptance on real touch hardware and mixed display scales ([canvas-verification.md](canvas-verification.md) records the desktop gesture baseline only).
- **Screen readers and assistive technology** — announced focus order and reduced-motion behavior on real AT stacks.
- **Long-duration stability** — the 30-minute, 24-hour and 7-day endurance runs and the isolated game/workload comparisons of [session-cost.md](session-cost.md); short synthetic measurements cannot prove 7×24 operation.
- **Real calls and real-network monitoring** — acoustic echo, receiver-side delivery and network return paths; the phone companion stays loopback-rehearsed until a permitted private-network pilot ([remote.md](remote.md), [multi-device.md](multi-device.md)).
- **Real devices and hardware round-trip** — endpoint verification, plug/unplug, sleep recovery and sample-rate switching per the [hardware checklist](verification.md#hardware-checklist).
- **True-peak standard conformance and blind listening** — full ITU-R BS.1770 / EBU Tech 3341 test-set runs and matched-loudness blind comparisons remain open for the audition features ([audition.md](audition.md)).

**中文摘要**：物理触控板与混合 DPI、屏读、长时稳定（30 分钟/24 小时/7 天）、真实通话与真实网络返听、真机设备往返、完整标准符合性与盲听，均单独列出、需隔离环境与另行授权，不属于本审计范围，也不进入常规 CI。

## 7. Re-verify this document · 复核本文档

From a Git checkout at the repository root, with Node 24:

```bash
node --test tests/media.test.mjs tests/listeners.test.mjs tests/control.test.mjs \
  tests/workflow.test.mjs tests/canvas-templates.test.mjs tests/template-library.test.mjs
node scripts/check.mjs
```

The first command is the offline Node subset cited in [section 2](#2-capability-audit--现状能力审计); the second validates local links, licenses and private-data patterns across the repository, including this file. Native and browser evidence commands are listed per domain in [section 2](#2-capability-audit--现状能力审计) and run only on their documented platforms ([verification.md](verification.md)).

**中文摘要**：复核只需两条离线命令：运行第 2 节引用的六个 Node 测试文件，再运行 `node scripts/check.mjs` 校验链接与敏感信息模式。原生与浏览器命令仅在对应平台按其文档运行。
