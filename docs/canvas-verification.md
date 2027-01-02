# Single-canvas interaction checklist · 单层画布验收

[中文操作指南](node-studio.zh-CN.md) · [English guide](node-studio.md) · [Roadmap](sound-and-routing.md)

[Canvas gesture guide](canvas-gestures.md) · [画布手势指南](canvas-gestures.zh-CN.md)

The reference is the [ComfyUI frontend at f139c90](https://github.com/Comfy-Org/ComfyUI_frontend/tree/f139c90ddbb00255dc312dc386aeea0af560311e). The comparison covers common graph operations on one canvas. Use the upstream gesture and its visible result as the acceptance baseline before extending it for audio. Studio reuses [LiteGraph membership and rectangle tests](../third_party/litegraph/groups.js) with its DOM renderer, bounded compiler and local history.

以版本固定的 ComfyUI 前端为基线。先复现上游操作并补同样的测试，再扩展音频功能。优先直接复用来源和许可明确的代码，提交时同步核对来源、修改记录及许可。按操作逐项验收，不能以用例通过率代替体验还原度。音频设备、录音启动和宏授权都由宿主保留。

## Repeatable checks · 复现

Use Node 24 and `npm ci --ignore-scripts`. The browser fixtures run a stopped engine with synthetic devices. Run the checks from the repository root.

| Check | Command |
| --- | --- |
| I · [Mixed selection, links, channels and transfer](../tests/desktop/interaction_checks.mjs) | `node tests/desktop/browser.mjs --interactions-only` |
| V · [Viewport, occupied scrollbars and 4 display scales](../tests/desktop/camera_checks.mjs) | `node tests/desktop/browser.mjs --camera-only` |
| R · [Node and selection sizing](../tests/desktop/sizing_checks.mjs) | `node tests/desktop/browser.mjs --sizing-only` |
| C · [Groups, templates and appearance](../tests/desktop/canvas_tools_checks.mjs) | `node tests/desktop/browser.mjs --canvas-tools-only` |
| G · [Pointer and keyboard](../tests/desktop/gesture_checks.mjs) | `node tests/desktop/browser.mjs --gestures-only` |
| H · [Select and Hand tools](../tests/desktop/view_mode_checks.mjs) | `node tests/desktop/browser.mjs --view-mode-only` |
| P · [Patch and group](../tests/desktop/patch_checks.mjs) | `node tests/desktop/browser.mjs --patch-only` |
| W · [Widgets](../tests/desktop/widget_checks.mjs) | `node tests/desktop/widget_checks.mjs` |
| M · [Transactions](../tests/canvas-links.test.mjs) | `node --test --test-concurrency=1 tests/canvas-*.test.mjs` |
| S · Whole Studio | `npm run test:studio` |

| Area · 操作 | Expected result · 验收要点 | Check |
| --- | --- | --- |
| Camera · 视口 | A wheel cycle around a fixed pointer preserves world coordinates and all routes. Fit near a scrollbar threshold, toggle the inspector and wait for a stable map and dimensions. | V |
| Resize · 尺寸 | Resize XY and notes with their content. Check the wire anchors, opposite corner, eight selection handles, fixed gaps, collapsed and pinned items, template sizes and cancel. Fit after a resize without reflowing channels. Double-click a corner to restore the original dimensions. | R, M |
| Arrange · 排列 | Verify six alignments, two distribution axes and both size matches. Disable invalid actions. Undo without restoring an earlier mix. | R, M |
| Navigation · 导航 | Wheel and drag keep the pointed region in view. Middle or Space drag from a title leaves the card in place. | G, S |
| Select / Hand · 选择与抓手 | H pans from any card, even at Fit. V restores editing. In Drag mode, Ctrl/Cmd-drag starts a marquee from an FX card title as well as the background. Cancel from a selected frame to recover the frame selection. Check arrow navigation, keyboard focus, a blur mid-pan, cancellation, remounts, text entry and undo isolation in a stopped scene. | H |
| Focus · 对焦 | Period, F and the selection toolbar frame positionable objects, including channels, groups and bends. With no such selection, frame all visible objects. Check reduced motion, interruption and the unchanged Fit button. | [V](../tests/desktop/fit_motion_checks.mjs), G, P |
| Selection · 点选 | Toggling membership and opening a context menu on a member preserve the intended set. | G, P |
| Interrupted gestures · 拖动中断 | Transfer actual pointer capture during a card or input/output drag. Check cancellation, blur, clean guides, unchanged links, and a fresh drag with one undo. Studio restores cancelled edits, including an explicit cancel where the upstream canvas may keep the movement. 只有正常松手才保存移动。失焦和指针取消还原原位，临时连线一并清除。 | [Node](../tests/canvas-pointer-loss.test.mjs), [Chromium](../tests/desktop/pointer_loss_checks.mjs) · `node tests/desktop/browser.mjs --pointer-loss-only` |
| Marquee · 框选 | Shift adds and Alt subtracts from the initial snapshot. Esc restores it. Move a channel, cards, a reroute and their enclosing group by exactly the same displacement. Undo and redo, then delete two selected effect wires and undo. | G, I |
| Movement · 移动 | Pinned cards stay put. Alt-drag creates an independent copy without external edges. | G, M |
| Search · 检索 | Background creation offers a target and adds a detached card at the pointer. Aliases work across languages. | G |
| Drop on background · 拖空 | Cancelling changes nothing. A branch keeps the old destinations. Only wireable choices appear. | G, M |
| Ports · 端口 | Click both ends, validate A/B and reject cycles. Preview fan-out edits and reject stale destinations. | G, M, P |
| Wires · 线段 | Shift-drag from the stroke before a bend and then after it. Only the latter branch should share that bend. Disconnect the fan and undo once to restore both paths. Reconnecting a detached input manually starts a fresh cable. | G, P, M |
| Menus · 菜单 | Hit targets determine commands. Esc returns one level and narrow menus remain in view. | G, P |
| Mixed frames · 组合拖动 | Small frame first, large enclosing frame second. Grab the inner title, add a card, move and cancel. Repeat at a corner with guides off. Undo and Delete must dissolve only the frame. | [C](../tests/desktop/frame_members_checks.mjs) |
| Reroute sockets · 转接点接头 | Branch from the output socket to Mix B. Drag the shared point and check both paths. Pull the input socket to a new output, cancel, then confirm and undo once. Check both target ports, unrelated branches, stale links and cycles. | [Advanced links](../tests/desktop/comfy_next_checks.mjs) · `node tests/desktop/browser.mjs --comfy-next-only` |
| Groups · 分组 | Include a new card by its center. Move, resize, drag out, drag back and apply bypass. Pinned items stay fixed. Dissolving preserves the cards. | C, G, P |
| Group pin · 固定组框 | Pin the frame. Drag its header and corners, then move a card inside it. Release the pin with P and repeat. Check selection, undo, reload and the independent pin on each card. | C, M |
| Templates · 模板 | Place only internal links, assign distinct destinations, preserve styles, and undo the entire insert. Reject malformed, locked or oversized edits atomically. | C, M |
| Navigation · 导航 | Switch between drag and standard navigation, pan, zoom and toggle six-pixel edge and center guides. | C, G |
| Style · 样式 | Adjust group and card shape or color. Preview or cancel an adjustable translucent dashed bypass tint without modifying signals. | C |
| Group controls · 整组开关 | Only visible processors are eligible. Notes, devices, hidden members and recording controls stay independent. | G, M |
| Mixed states · 混合态 | Keyboard commands set or clear the entire selection. Undo restores mixed states. Header buttons have a separate restore function. | P, M |
| Presentation · 显示 | Pin, collapse or hide wires without changing DSP. Ports remain available. | G, W |
| Clipboard · 粘贴 | Paste cards from two sends into one bus. Check names, size, internal cables, unchanged original paths and undo/redo. Copies get fresh identities. Optional upstream paste previews the unchanged source and never reconnects external outputs. | G, I, M |
| History · 历史 | Delete does not bridge a fork or mixer. Ctrl+Z, Ctrl+Shift+Z and Ctrl+Y stay within graph edits, preserving later channel mutes. | G, M, P |
| Parameters · 参数 | Click to type, drag to adjust. Enter commits once, Esc restores. F8 remains a host action. | G, W, S |
| Minimap · 小地图 | Press inside or outside the viewport box, drag to the opposite edge, then scroll. The indicated world point stays at the centre, even beyond native scroll limits. Wheel steps multiply scale by 1.1 or 0.9. Check blur, secondary pointers and recovery after hiding the map. | [Pointer tests](../tests/canvas-map-pointer.test.mjs), V, G, P |

## Reproduction and differences · 对照基线

小地图内按下即居中，按住拖动时跟随指针。滚轮向上放大 10%，向下缩小 10%，超出缩放范围时保留当前视角。用方向键移动视角，按住 Shift 加大步幅。检查四个角，尤其是原生滚动条已到尽头时，视图仍应居中且不改变节点坐标。失焦、指针取消、隐藏后都应结束拖动。

The upstream [group algorithm](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphGroup.ts#L422-L470) checks node centers, reroute points and complete frame enclosure. The test starts with two outer cards selected, leaves the center card unselected, then moves the group. Moving the middle card outside must exclude it from movement and bypass. Dragging it back must restore both. Check the same trace with two interior cards. A visual frame never creates a second editing level.

对照时把第三张卡拖到框边，中心未进入时不应跟随。移入后拖动标题，检查全部可动成员的位移相同。移出后再旁路，框外卡片保持原状。拖动右下角跨过中心，组内计数随落点更新。转接点按落点判断。组内的设备只跟随位置，绝不通过组开关切换麦克风。录音和外部接线不进入模板。

Studio uses its own audio port checks, guarded mute and recording locks. Header switches can restore mixed processor states. Group templates are local detached copies. These audio adaptations and the DOM renderer remain distinct from the full ComfyUI runtime.

In Drag navigation, the [primary-button handler](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts#L2446-L2467) gives the rectangle priority over moving a card. For a [click without a rectangle](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts#L2736-L2768), the keys still held at release determine membership. Standard navigation still uses the initial modifiers for a card move. Studio reserves the frame header, device controls, ports and reroute handles for their own actions.

拖拽导航下，按住 Ctrl 或 Cmd 从效果卡片标题拖出矩形，卡片应留在原位。仅点击时，松开鼠标时仍按住修饰键才切换成员。先松开修饰键则只选当前卡片。已有组框选区时取消框选，组框应恢复选中。检查 H、M。

## Source comparison · 源码逐项对照

| Reference at f139c90 | Studio result or next check · 当前差异与下一步 |
| --- | --- |
| [Tool selector](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/components/graph/CanvasModeSelector.vue), [keys](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/platform/keybindings/defaults.ts#L216-L226), [primary button](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts#L2454-L2475) | H and V select distinct tools in both navigation modes. Studio uses an inert DOM board and camera translation. 仅锁定画布编辑，调音台、停止混音和小地图仍可用。 |
| [DragAndScale](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/DragAndScale.ts#L150-L205) and [wheel input](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts#L3896-L3943) | Ported the camera and wheel recognition. The graph stays in logical pixels with native scroll. 视口变换独立于节点位置。画布仍有边界。 |
| [Corner resize](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/packages/graph-model/src/arrange/cornerResize.ts) and [snap solver](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/packages/graph-model/src/arrange/snapSolver.ts) | Direct ports for channels, effects, notes and frames. 四角固定对角。尺寸下限按内容计算。检查改动两端设备尺寸后端口与线头重合。 |
| [Selection resize](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/browser_tests/tests/selection/selectionResize.spec.ts) and [alignment](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/renderer/core/canvas/smartGuides/useAlignSelection.ts) | Ported the two layout algorithms and exposed all ten actions. 多选缩放保留间距。支持卡片移动、缩放、排列撤销。分布后继续拖动可吸附等间距，按住 Shift 切换为网格。 |
| [Edge pan](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/renderer/core/canvas/useAutoPan.ts) | Card and FX cable drags reuse the speed curve. 到边界自动滚动。移出边缘、取消或失去焦点时停止。设备接线使用宿主的停靠逻辑。 |
| [Group and link selection](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts) | Header Delete dissolves the frame. Reuse [selection intent](../third_party/comfyui/selectionIntent.js) and [hit tests](../third_party/litegraph/marquee.js). 先选卡片、分组和转接点，空选区再判断连线。可按 Ctrl 逐条追加。 |
| [Frame pin](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphGroup.ts#L281-L298) and [P command](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/composables/useCoreCommands.ts#L607-L621) | P acts on selected frames and cards. Studio also provides a button in the frame header and saves the frame pin locally. 固定组框不会连带固定框内卡片。 |
| [Reroute chains](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraph.ts#L1892-L1977) and [changing the source](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/canvas/LinkConnector.ts#L899-L938) | Follow the links through the grabbed point. Studio requires confirmation for multiple targets and rejects the entire change if any destination fails validation. 只改经过该点的分支。目标有一处无效就全部保留原状。 |
| [Link drag](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphCanvas.ts) | Drop on a compatible body and move a connected input. [Free slot lookup](../third_party/litegraph/slots.js) runs for both preview and drop. Shift+drag from a cable or reroute point branches from the wire source, matching `dragFromLinkSegment` and `dragFromReroute`; reroute drags reuse the [edge pan](../third_party/comfyui/edgePan.js) curve. 优先空输入，满载、环路、跨发送和取消时原线不变。按住 Shift 从线缆或转接点拖出即从线源分叉；转接点拖动复用边缘平移速度曲线。 |
| [Selection toolbox](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/components/graph/SelectionToolbox.vue) | F2 and context menus edit local titles. Right-click for colors. 改名、样式与分组编辑可撤销。跨路径粘贴只带内部连线。[浏览器专项](comfy-next-browser-acceptance.md)覆盖 Alt+F10、方向键与等距吸附。 |

In a stopped synthetic graph, the previous fit calculation for a 1,764-pixel board in a 966 × 440 viewport rounded up to 967 pixels. Classic scrollbars then changed the measured space. At `157c5f2`, 43 transitions occurred over 44 animation frames. After separating the camera from layout, only the initial resize changed the sample. Check V with three threshold widths (966, 967, 973), 32 anchored wheel steps, two chains, moved channels, a frame and a note. At each of 100%, 125%, 150% and 200% browser display scale, discard five frames after each change and compare the following 48. Verify the scroll ranges, card or frame position, scale and minimap visibility together. Check the logical layout and SVG paths before and after the wheel cycle, details panel and fit.

## Performance check · 性能复测

On 2026-12-30, compare `fe8a616` with the new renderer on the same Windows host in headless Chrome at 1440 × 900, reduced motion, stopped synthetic 8 × 8 mix, all sends enabled. Test in baseline, candidate, candidate, baseline order. For the large board, use 16 stream racks of four processors and 12 notes each. Start one real pointer drag, deliver 20 move events on the captured target, force layout after each move and exclude the first three from timing. Observe attribute and subtree changes on both wire layers and the minimap. Verify nonzero movement, scroll the viewport, hide the document for 270 ms after settling, and restore visibility.

| Case | Median synchronous handler and layout time, before → after | Mutations over 20 moves |
| --- | --- | --- |
| Move an input without effects | 3.0–3.1 → 0.5–0.6 ms | 3,319 → 1,553 |
| Move one effect among 256 cards | 4.8–5.1 → 0.3–0.4 ms | 50,494 → 442 |

Both runs resumed and had zero observed mutations during the hidden sample. The large-board median through the next animation frame ranged from 8.3–8.9 ms before and 6.2–8.2 ms after. These short measurements cover synthetic rendering on one machine. They do not measure hardware audio latency or long-term GPU load.

Repeat the same sequence against `157c5f2` for the resizing and camera work. The synchronous median for the bare input was 0.4–0.6 ms across both builds and 0.3 ms for the dense board. The mutation counts remained 1,553 and 442, with zero hidden mutations and successful recovery. Dense-board time through the next frame was 5.9–9.1 ms on the baseline and 6.9–7.6 ms on the candidate. The ranges overlap. The test covers movement, not simultaneous resizing of 256 widgets or a hardware audio workload.

### Render budget · 渲染预算（2026-12-31，仅 Node 合成测量）

Scope: large-canvas render path only, at base `f9c4270`. Measured on Linux with Node 24.22.3, without a browser or npm install, using a minimal DOM shim (`tests/canvas-dom-shim.mjs`) that runs the real `canvasBoard`, `canvasWires` and `canvasFrames` modules on synthetic scenes shaped like the large board above: `racks × (4 processors + 12 notes)` plus two bus racks, giving 68 / 132 / 260 cards and 22 / 42 / 82 wires. The shim counts layout offset reads, rect reads, wire `d` attribute writes, style writes and element creation. Operation counts are the primary, deterministic metric; shim wall time is secondary and is never a browser timing. Reproduce with `node tests/canvas-render-budget.bench.mjs` and `node --test --test-concurrency=1 tests/canvas-render-budget.test.mjs`.

Baseline finding: every `place()` render remeasured the whole wire layer even when no cable input had changed — 94 / 182 / 358 offset reads per render (68 / 132 / 260 cards) and 22 / 42 / 82 path rebuilds, with zero DOM writes, because the applied-path cache already suppresses identical `d` values. In a real browser each offset read after an external invalidation forces a synchronous layout, so this was repeated layout work with no observable output.

Change: `apps/studio/canvas-render-budget.mjs` is a pure module (no DOM, timers or audio) that keeps the last applied signature of the six inputs cable geometry depends on — layout reset, card visibility, bus-sum positions, channel boxes, cable bends and line-visibility flags. `canvasBoard.place()` remeasures only when one of them changed. Ordering, class/hidden updates, sum placement and the returned changes map still run every render. Signatures sort map keys and length-prefix them, so a journal restore that reorders entries cannot force a redraw and key delimiters cannot collide. Unusable geometry fails open: a non-list bend, non-finite point, box, flag value or bus-sum position requests a remeasurement on every pass and invalidates the last applied signature, so the next valid geometry remeasures before identical valid renders skip again. Sizes stay bounded by the app's own caps (512 bends, 1024 flags, session-sized channel boxes). One signature string plus sum positions per mount: no timers and no growth.

| Scene | Offset reads per no-change render, before → after | First place | 20-move drag, per move |
| --- | --- | --- | --- |
| 68 cards / 22 wires | 94 → 0 | unchanged | ~7 offset reads, 6 `d` writes, ~2.9 rect reads |
| 132 cards / 42 wires | 182 → 0 | unchanged | same |
| 260 cards / 82 wires | 358 → 0 | unchanged | same |

Disabled and recovery regressions are covered by the tests: the first place, `view.reset()`, a remount and every trigger (hidden sends, moved channel boxes, inserted bends, changed flags, layout reset) force a full remeasure, and consecutive unusable locations, bend lists, points, flag values and bus-sum positions fail open with recovery on the next valid geometry. A skipped render keeps every applied path equal to a brute-force recomputation from the current card, sum and channel geometry, including `.hit` and `.under` alignment for hit testing; board child order and the changes map are unaffected. The full pure suite (260 tests) and `node scripts/check.mjs` pass at the time of writing.

Negative findings, recorded instead of changed:

- The drag path is already minimal: one move rewrites only the affected cable endpoints (6 `d` writes for a mid-chain card = 2 links × 3 paths) and reads the board rect about three times (`point()`, edge-pan bounds, guide width). Its two forced layout cycles per move come from the write→read order (card writes, then anchor reads); removing one would need moved-card anchors computed from model coordinates instead of `offsetLeft`, which can diverge subpixel from browser rounding and cannot be verified without a browser here. Deferred.
- The duplicated board rect in `positionSelection()` runs only while the selection toolbox is visible, which a drag hides at start. It affects scroll and reposition renders, not per-move drag cost. Not worth the churn.
- Active smart guides rebuild their `<i>` lines on every move inside `canvas-frames` (outside this task's scope; recorded only).
- The minimap is already incremental (#41–43) and was left untouched.

Unverified: real browser layout and paint timings, device-pixel rounding of `offsetLeft` against written style coordinates, hidden-card offsets (the shim does not model `display:none` zeroing), minimap mutation counts under real MutationObserver delivery, GPU and paint cost, and audio behaviour beyond the asserted module purity. No hardware, session, GPU or native work was run. No upstream code was ported for this change; the ComfyUI_frontend `f139c90` comparison table above is unaffected. New files carry AGPL-3.0-only headers.

中文摘要：大画布渲染路径改为脏区跳过——纯模块记录上次应用时的六类几何输入签名，仅在变化时重新测量布线；跳过的渲染零布局读取，且每条已应用路径与按当前几何暴力重算逐条一致。首绘、重置、重挂载与各类触发仍全量重测。浏览器实测指标（布局/绘制时间、设备像素取整、小地图变异数）仍未验证。

### Browser observation entry · 浏览器观察入口（TEST-ONLY，2026-12-31）

`node tests/desktop/browser.mjs --canvas-render-budget-browser` is an explicit opt-in branch, never part of the default suite. It runs inside the controlled software-Chrome runner on one fresh synthetic page and mounts the production canvas modules on the production-legal 8 × 8 scenes from `tests/canvas-budget-browser-scene.mjs` (4/8/16 send racks; 64/128/256 cards), whose legality through `rackPlan`, `saveScene`, `loadScene` and `readScenes` is checked without a browser by `node --test tests/canvas-budget-browser.test.mjs`. It reports observational wall times and frame samples — mount, first place, no-change renders, and a 20-move drag with per-move `d`-write and offset-read deltas — and asserts the strict functional invariants: skipped renders perform zero layout reads and zero path writes with byte-identical paths, every applied path equals a brute-force recomputation, each geometry trigger remeasures, unusable input fails open and recovers, the trusted drag applies its exact intended motion, neighbouring cables stay identical, and no host traffic, pointer capture or animation frames leak. Teardown restores the instrumentation even when a stage fails. This entry measures the candidate checkout only; a baseline would need a second checkout, which it never creates. Its numbers are no speedup claim and no hardware fps, DPI, GPU or audio acceptance claim.

中文摘要：浏览器渲染预算观察入口为显式 opt-in 分支（默认套件不包含），仅报告观察性计时并断言严格功能不变量；只测当前检出，不构成加速对比，也不作硬件帧率、DPI、GPU 或音频验收声明。

### Shared reroutes and frame pins · 共享转接点与组固定

Fedora, Node 24, headless Chrome 159, software rendering, four logical CPUs. Three runs per version compared `a45f1d8` with `8735341` and `58312c3` (the same Studio code). All three sizes retained zero layout reads and zero path writes over ten unchanged placements. Each drag used a median of 10 offset reads and 6 path writes per move. Hidden views resumed correctly, and the completed drag left no pointer capture or pending animation frames. In the 260 card Node fixture the drag still used 7 offset reads and 6 path writes per move.

| Chrome cards | Mount, baseline → candidate | Wait for next frame, baseline → candidate |
| --- | --- | --- |
| 64 | 109.5 → 108.6 ms | 12.10 → 11.95 ms |
| 128 | 285.0 → 290.0 ms | 11.80 → 11.65 ms |
| 256 | 959.8 → 966.6 ms | 12.05 → 11.90 ms |

The table gives the median of three mount measurements and the median of three 20-move frame-wait medians. Mounts on the 256 card fixture ranged from 698 to 971 ms on the shared host. The fixture measures ordinary cards and cables. Use the socket and frame cases above to check shared bends and pin gestures separately.

三轮软件渲染观察使用普通卡片和连线。表中为挂载时间与下一帧回调等待时间的中位数。共享弯点和组固定需另按上方操作逐项验收。

## Further validation · 仍需验证

Sharing a reroute is limited to a single send or bus. A tap into a sibling send shares the upstream signal and keeps separate cable geometry. Studio has no floating, unconnected reroute chains. Repeat the route-building task with experienced ComfyUI users, record errors and corrections, and compare completion times. Test mixed-DPI displays and recovery after sleep. Check accessibility and touchpad gestures at each scale.

实机收听、真实设备拔插、混合 DPI 下跨屏拖动和长时稳定性要单独验证。图中存在连线只说明配置已建立。实际送达必须在接收端确认。
