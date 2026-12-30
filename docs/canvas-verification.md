# Single-canvas interaction checklist · 单层画布验收

[中文操作指南](node-studio.zh-CN.md) · [English guide](node-studio.md) · [Roadmap](sound-and-routing.md)

The reference is the [ComfyUI frontend at f139c90](https://github.com/Comfy-Org/ComfyUI_frontend/tree/f139c90ddbb00255dc312dc386aeea0af560311e). The comparison covers common graph operations on one canvas. Use the upstream gesture and its visible result as the acceptance baseline before extending it for audio. Studio reuses [LiteGraph membership and rectangle tests](../third_party/litegraph/groups.js) with its DOM renderer, bounded compiler and local history.

以版本固定的 ComfyUI 前端为基线。先复现上游操作并补同样的测试，再扩展音频功能。优先直接复用来源和许可明确的代码，提交时同步核对来源、修改记录及许可。按操作逐项验收，不能以用例通过率代替体验还原度。音频设备、录音启动和宏授权都由宿主保留。

## Repeatable checks · 复现

Use Node 24 and `npm ci --ignore-scripts`. The browser fixtures run a stopped engine with synthetic devices. Run the checks from the repository root.

| Check | Command |
| --- | --- |
| C · [Groups, templates and appearance](../tests/desktop/canvas_tools_checks.mjs) | `node tests/desktop/browser.mjs --canvas-tools-only` |
| G · [Pointer and keyboard](../tests/desktop/gesture_checks.mjs) | `node tests/desktop/browser.mjs --gestures-only` |
| P · [Patch and group](../tests/desktop/patch_checks.mjs) | `node tests/desktop/browser.mjs --patch-only` |
| W · [Widgets](../tests/desktop/widget_checks.mjs) | `node tests/desktop/widget_checks.mjs` |
| M · [Transactions](../tests/canvas-links.test.mjs) | `node --test --test-concurrency=1 tests/canvas-*.test.mjs` |
| S · Whole Studio | `npm run test:studio` |

| Area · 操作 | Expected result · 验收要点 | Check |
| --- | --- | --- |
| Navigation · 导航 | Wheel and drag keep the pointed region in view. Middle or Space drag from a title leaves the card in place. | G, S |
| Focus · 对焦 | Period frames selected effects. The full graph fits when the selection is empty. | G, P |
| Selection · 点选 | Toggling membership and opening a context menu on a member preserve the intended set. | G, P |
| Marquee · 框选 | Shift adds and Alt subtracts from the initial snapshot. Esc restores it. | G |
| Movement · 移动 | Pinned cards stay put. Alt-drag creates an independent copy without external edges. | G, M |
| Search · 检索 | Background creation offers a target and adds a detached card at the pointer. Aliases work across languages. | G |
| Drop on background · 拖空 | Cancelling changes nothing. A branch keeps the old destinations. Only wireable choices appear. | G, M |
| Ports · 端口 | Click both ends, validate A/B and reject cycles. Preview fan-out edits and reject stale destinations. | G, M, P |
| Wires · 线段 | Insert at a specific port. A draggable bend changes geometry only. Deleting a selected FX link leaves the send enabled. | G, P, M |
| Menus · 菜单 | Hit targets determine commands. Esc returns one level and narrow menus remain in view. | G, P |
| Groups · 分组 | Include a new card by its center. Move, resize, drag out, drag back and apply bypass. Pinned items stay fixed. Dissolving preserves the cards. | C, G, P |
| Templates · 模板 | Place only internal links, assign distinct destinations, preserve styles, and undo the entire insert. Reject malformed, locked or oversized edits atomically. | C, M |
| Navigation · 导航 | Switch between drag and standard navigation, pan, zoom and toggle six-pixel edge and center guides. | C, G |
| Style · 样式 | Adjust group and card shape or color. Preview or cancel an adjustable translucent dashed bypass tint without modifying signals. | C |
| Group controls · 整组开关 | Only visible processors are eligible. Notes, devices, hidden members and recording controls stay independent. | G, M |
| Mixed states · 混合态 | Keyboard commands set or clear the entire selection. Undo restores mixed states. Header buttons have a separate restore function. | P, M |
| Presentation · 显示 | Pin, collapse or hide wires without changing DSP. Ports remain available. | G, W |
| Clipboard · 粘贴 | Copies get fresh identities. Optional upstream paste previews the unchanged source and never reconnects external outputs. | G, M |
| History · 历史 | Delete does not bridge a fork or mixer. Ctrl+Z, Ctrl+Shift+Z and Ctrl+Y stay within graph edits, preserving later channel mutes. | G, M, P |
| Parameters · 参数 | Click to type, drag to adjust. Enter commits once, Esc restores. F8 remains a host action. | G, W, S |
| Minimap · 小地图 | Show frames, links and viewport, navigate, hide links or hide the entire map. Hidden views have no polling loop. | G, P |

## Reproduction and differences · 对照基线

The upstream [group algorithm](https://github.com/Comfy-Org/ComfyUI_frontend/blob/f139c90ddbb00255dc312dc386aeea0af560311e/src/lib/litegraph/src/LGraphGroup.ts#L422-L470) checks node centers, reroute points and complete frame enclosure. The test starts with two outer cards selected, leaves the center card unselected, then moves the group. Moving the middle card outside must exclude it from movement and bypass. Dragging it back must restore both. Check the same trace with two interior cards. A visual frame never creates a second editing level.

对照时把第三张卡拖到框边，中心未进入时不应跟随。移入后拖动标题，检查全部可动成员的位移相同。移出后再旁路，框外卡片保持原状。拖动右下角跨过中心，组内计数随落点更新。转接点按落点判断。组内的设备只跟随位置，绝不通过组开关切换麦克风。录音和外部接线不进入模板。

Studio uses its own audio port checks, guarded mute and recording locks. Header switches can restore mixed processor states. Group templates are local detached copies. These audio adaptations and the DOM renderer remain distinct from the full ComfyUI runtime.

## Performance check · 性能复测

On 2026-12-30, compare `fe8a616` with the new renderer on the same Windows host in headless Chrome at 1440 × 900, reduced motion, stopped synthetic 8 × 8 mix, all sends enabled. Test in baseline, candidate, candidate, baseline order. For the large board, use 16 stream racks of four processors and 12 notes each. Start one real pointer drag, deliver 20 move events on the captured target, force layout after each move and exclude the first three from timing. Observe attribute and subtree changes on both wire layers and the minimap. Verify nonzero movement, scroll the viewport, hide the document for 270 ms after settling, and restore visibility.

| Case | Median synchronous handler and layout time, before → after | Mutations over 20 moves |
| --- | --- | --- |
| Move an input without effects | 3.0–3.1 → 0.5–0.6 ms | 3,319 → 1,553 |
| Move one effect among 256 cards | 4.8–5.1 → 0.3–0.4 ms | 50,494 → 442 |

Both runs resumed and had zero observed mutations during the hidden sample. The large-board median through the next animation frame ranged from 8.3–8.9 ms before and 6.2–8.2 ms after. These short measurements cover synthetic rendering on one machine. They do not measure hardware audio latency or long-term GPU load.

## Further validation · 仍需验证

Repeat the same route-building task with experienced ComfyUI users, log slips and corrections, and compare completion time. Repeat on mixed-DPI monitors and after sleep. Check accessibility and touchpad gestures at each scale. Record remaining differences before adding new gestures.

实机收听、真实设备拔插、混合 DPI 下跨屏拖动和长时稳定性要单独验证。图中存在连线只说明配置已建立。实际送达必须在接收端确认。
