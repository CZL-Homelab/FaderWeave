# 在画布上搭建声音工作流

[English](node-studio.md) · [技术设计](architecture.md) · [采访接线](multi-device.zh-CN.md)

**0.7 已支持立体声节点编排。** 打开桌面版的「效果图」，在左上选目标，或到「路由」点选连线后点 FX。每条发送可以独立处理，总线处理位于汇总后、最终安全限幅之前。发送和总线的选择沿用原来的矩阵。

1. 左侧搜索节点。点选连线后点效果即可插入。可以拖动端口，也可以依次点击输出与输入，或在右侧选择信号来源。拖动卡片只改变位置。
2. 选择一个处理节点，使用「前移」「后移」调整顺序。并行处理可将原声和效果声接到双路混音器，用 A、B 两路的增益调节比例。混音器旁路只通过 A。未接端口是静音，整图切到原声时会恢复直通。已有的通道静音始终优先。
3. 使用「便签」记下用途。文字和位置只保存在本机场景中。演练、试运行期间的改动在停止时丢弃。普通场景可保存效果和便签，重新绑定设备会清除受影响的效果图。
4. 每张图最多 16 个处理节点和 12 张便签。每个混音最多 16 张图和 64 个处理节点。每个输入只接一条线，输出可以分支。禁止反馈环路。断开输出会切断该路径。原来的通道处理和总线限幅仍然有效。

## 0.8 · 调音和试听

11 套模板可以作为起点。选择六段均衡后，点选频段，横向拖动调整频率，纵向调整增益，Q 值可精确输入。曲线根据当前串联的均衡器计算。用「并行 · 房间混响」把干声直送 A，在 B 调返回量。双轴板控制混响空间和阻尼，湿声另调。复制整图只在本次打开画布时有效。底部显示所选总线所有发送汇总、限幅后的峰值。

- 基础处理包括增益、声像、立体声宽度、单声道、左右交换、反相、双路混合和软饱和。
- 滤波和动态处理包括低切、高切、参数均衡、低频和高频搁架、噪声门、压缩、峰值限幅、消齿音、三段抑噪。
- 时间与调制效果包括延迟、混响、合唱、镶边、移相和颤音。带延迟缓冲的节点全局最多 8 个。静音和改线会清除受影响的历史样本，也可能提前截断共享混响的尾音。

这些处理器使用独立实现。导入时请逐项核对，专有效果参数不会自动转换。

以下是采访工作流示例及后续设计。完整节点库按 0.7 至 0.9 分阶段建设，网络音频与硬件扩展另行验证。

## 搭一套采访混音

选中一条连线，搜索效果器并插入。把第二个效果器移到第一个前面，对比处理顺序带来的听感变化。从同一输出拉出多条线可以并行处理，再通过混音器汇总，每路单独控制增益和静音。

```text
主持人主麦 → 噪声门 → EQ → 压缩 → 主持人通道 ────────┐
                                     └─ 发送 → 混响 ─┤
嘉宾麦克风 → 低切 → 嘉宾通道 ────────────────────────┤
播放器 → 音乐通道 ───────────────────────────────────┤
                                                     ↓
                                                 节目混音器
                                                     ↓
                                             总线 EQ → 输出限幅
                                                     ↓
                                                 节目输出 ──→ OBS 端点
                                                     └─ 分接 → 录音节点
```

**节目输出** 指织声台内部最终的数字信号。录音节点在信号送入设备前分接，静音和限幅与节目输出保持一致，无需回采，也不多占一条播放总线。为嘉宾单独做耳返时，需要排除本人的干声，**还要排除所有含有本人声音的效果回路**。例如共享混响里混入了嘉宾的声音，就要断开这路混响返听，或只用其余音源另做一份。最后在接收端核对。

调音台、矩阵和画布共用一份混音状态。通道和总线保留稳定标识，效果链可以展开。矩阵单元格控制直达发送，间接路径可展开查看。断开直达连线后，其他分支仍须可见。移动节点、弯折线缆和编辑纯文本便签只影响布局。支持搜索插入、键盘排序、撤销，以及应用前预览会受影响的输出。

## 借鉴和复用 ComfyUI

以下链接锁定本次查阅的源码版本。已从 ComfyUI 前端的 MIT 许可 LiteGraph 子目录改编[拓扑排序与自动布局](../third_party/litegraph/order.js)。[修改记录和版权声明](../THIRD_PARTY_NOTICES.md#litegraph-in-comfyui)随软件分发。

| 源码 | 在织声台中的用途 |
| --- | --- |
| ComfyUI 核心 · [循环诊断](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/execution.py#L960-L982)、[类型检查](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/execution.py#L1056-L1074)、[识别输出节点](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/execution.py#L1293-L1304) | 报错时指出具体连线和环路。从启用的输出与电平表反向查找需要运行的处理节点。音频回调内不运行批处理任务或复用历史计算结果。 |
| ComfyUI 前端 · [便签节点](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/extensions/core/noteNode.ts#L12-L38)、[连线转折点](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/src/LGraph.ts#L1912-L1944)、[工作流序列化](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/src/LGraph.ts#L2821-L2843) | 将批注和连线形状保存在场景里，编译音频执行计划时移除。保存、撤销、重新载入后保留节点标识。 |
| 原版 LiteGraph · [带类型的输出](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/src/litegraph.js#L3477-L3488)、[输入](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/src/litegraph.js#L3567-L3580)、[连线检查](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/src/litegraph.js#L4382-L4398) | 优先评估小范围源码复用。在现有接线手势下验证每个输入端只接一条线、每个输出端可分多路。多路相加须经过明确的混音器输入。区分音频、侧链和电平表端口。 |

[核心许可](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/LICENSE#L1-L4)为 GPL v3，[前端包](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/package.json#L1-L8)声明 GPL-3.0-only。[前端内的 LiteGraph 目录](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/LICENSE#L1-L19)与[原版 LiteGraph](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/LICENSE#L1-L19)均有 MIT 许可声明。实际改编前应逐文件核对来源，锁定提交和路径，保留原有声明，注明修改日期和内容，并执行[分发检查](../THIRD_PARTY_NOTICES.md#future-imports-and-distribution)。织声台原创模块保持 AGPL-3.0-only。

## 分阶段建设节点库

[Potato 手册](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf)和 [Remote API](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf)描述了常见控制项。只读静态检查 Potato 3.1.2.2 时也能看到 `StripComp`、`StripGate`、`BusMode`、`RecordMode` 等标签。仅凭名称无法确定算法、听感或参数换算关系。每项映射经过验证之前，沿用[已有 XML 兼容范围](desktop.md#compatibility)。

| 阶段 | 节点与行为 |
| --- | --- |
| 1 · 基础链路 | 将已有低切、噪声门、立体声联动压缩、单声道、增益、声像、电平表和输出安全限幅呈现为节点。增加混音器与立体声输出，支持静音和左右声道互换。保留旧场景的声音和宏按钮目标。 |
| 2 · 人声 | 展开[压缩与噪声门参数](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf#page=12)。两者都有阈值和时间参数，压缩可调压缩比和拐点，噪声门可调保持时间和衰减量。[降噪](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=23)作为单独的可选节点，提供学习、强度和旁路。学习得到的噪声特征仅留在内存中。 |
| 2 · 音色 | 参考 [INTELLIPAN](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=19) 设计调节音色、立体声位置或调制的二维面板，同时提供数字输入和复位。通道和总线提供[六段参数均衡](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=29)，支持滤波器类型、频率、增益、Q 值和 A/B 对比。 |
| 3 · 并行效果 | 支持推子前后发送、[立体声混响和多抽头延迟](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=35)。返回只含湿声，各总线独立调节返回量。推子前发送也受静音控制。延迟反馈仅在效果器内部实现并限制强度。 |
| 4 · 录音 | 先从节目输出分接立体声录音。验证静音、时间对齐和存储故障处理后，再增加同步的通道分轨录音。 |
| 后续 · 硬件和格式 | [外部 FX1/FX2](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=39) 采用明确核对过的发送与返回设备对。Potato 的外部效果路由使用 ASIO，织声台当前使用 WASAPI。先定义声道布局和转换规则，再考虑复合、上混和单声道提取等[多声道总线模式](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf#page=14)。 |

## 实时处理与录音规则

- **先编译后应用。** 将带版本的节点、端口类型、连线和布局与当前设备绑定分开。检查节点类型、数值范围、声道数、内存和延迟预算。拒绝环路，包括侧链和可识别的设备回路。外部声学反馈仍需人工核查。编辑无效时继续运行上一份计划，载入场景保持停机。
- **区分时钟。** 在音频线程外按依赖关系生成执行计划并分配缓冲区。同一时钟域内的共享分支只计算一次。独立设备间使用有上限的队列和漂移校正。按节点声明的延迟对齐并行分支。音频块边界切换计划，旧状态在线程外回收。渲染时不加锁、不分配内存、不读写文件、不处理界面消息。
- **区分旁路与静音。** 插入效果旁路时，平滑切换到延迟已对齐的干声。辅助效果返回旁路时应关闭湿声。静音必须切断相关发送和录音分支，包括推子前发送。重新打开前清理缓冲和效果尾音。无法单独移除已静音音源时，重置整条共享返回。已经送给下游的样本无法撤回。
- **录音须在本机确认。** [Potato 的推子前录音](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=42)可以忽略静音。织声台计划让录音分支始终遵守音源和所选总线的静音。取得同意后在本机选择保存位置，逐轨勾选待录音轨，再单独点击开始。最小化时也能查看录音轨道、时长并停止。场景、宏、远程指令或重连都不得恢复待录状态、文件路径或自动开始录音。
- **保护播放。** 带时间戳的样本进入有上限的写盘队列。队列溢出、磁盘故障或设备更换时，停止录音，标明文件不完整，保存仍可恢复的数据。其余播放链路继续工作。默认方案不做预录，禁止无提示覆盖文件。

## 实录前验收

1. 在[虚拟测试环境](virtual-testing.md)中对比旧场景与固定混音器的输出。验证插入、重排、旁路、撤销、保存和还原便签。端口不匹配、环路和超出预算的计划均应被拒绝，现有声音保持不变。
2. 向干湿分支送入脉冲和可区分的合成信号。逐一检查延迟对齐、限幅上限、长尾音期间静音、快速重开，以及每条返听和录音分支的嘉宾隔离。
3. 用内存写入器模拟慢盘、磁盘写满和断连。验证各轨等长、故障可见、音频线程无阻塞、载入场景不录音。与相同负载的固定链路对比最慢音频块耗时、队列深度和重新同步次数。
4. 上述检查完成并取得明确许可后，再在独立环境里分别核实保存位置、外部回路延迟、接收端静音和录制文件。个人音频、预设和截图不得进入公开测试样例。
