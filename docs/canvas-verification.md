# Single-canvas interaction checklist · 单层画布验收

[中文操作指南](node-studio.zh-CN.md) · [English guide](node-studio.md) · [Roadmap](sound-and-routing.md)

The reference is the [ComfyUI frontend at f139c90](https://github.com/Comfy-Org/ComfyUI_frontend/tree/f139c90ddbb00255dc312dc386aeea0af560311e). The comparison covers common graph operations on one canvas. The implementation uses Studio's own DOM, compiler and local history. It does not embed the ComfyUI runtime.

目标是让熟悉 ComfyUI 的人能沿用常用操作。下面按操作和可观察结果验收。表格覆盖功能行为，90%–95% 的体验目标还需熟练用户实际操作评估。音频设备、录音启动和宏授权都由宿主保留。

## Repeatable checks · 复现

Use Node 24 and `npm ci --ignore-scripts`. The browser fixtures run a stopped engine with synthetic devices. Run the checks from the repository root.

| Check | Command |
| --- | --- |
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
| Groups · 分组 | Create, name and dissolve a frame without deleting its contents. Frame membership is explicit. | G, P |
| Group controls · 整组开关 | Only visible processors are eligible. Notes, devices, hidden members and recording controls stay independent. | G, M |
| Mixed states · 混合态 | Keyboard commands set or clear the entire selection. Undo restores mixed states. Header buttons have a separate restore function. | P, M |
| Presentation · 显示 | Pin, collapse or hide wires without changing DSP. Ports remain available. | G, W |
| Clipboard · 粘贴 | Copies get fresh identities. Optional upstream paste previews the unchanged source and never reconnects external outputs. | G, M |
| History · 历史 | Delete does not bridge a fork or mixer. Ctrl+Z, Ctrl+Shift+Z and Ctrl+Y stay within graph edits, preserving later channel mutes. | G, M, P |
| Parameters · 参数 | Click to type, drag to adjust. Enter commits once, Esc restores. F8 remains a host action. | G, W, S |
| Minimap · 小地图 | Show frames, links and viewport, navigate, hide links or hide the entire map. Hidden views have no polling loop. | G, P |

## Further validation · 仍需验证

Repeat the same route-building task with experienced ComfyUI users, log slips and corrections, and compare completion time. Repeat on mixed-DPI monitors and after sleep. Track alternate navigation presets, smart alignment guides and reusable framed templates separately.

实机收听、真实设备拔插、混合 DPI 下跨屏拖动和长时稳定性要单独验证。图中存在连线只说明配置已建立。实际送达必须在接收端确认。
