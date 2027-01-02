<p align="center">
  <img src="docs/images/faderweave.svg" width="100%" alt="FaderWeave · 织声台 — One mix, two views.">
</p>

<p align="center">
  <a href="https://github.com/CZL-Homelab/FaderWeave/actions/workflows/checks.yml"><img src="https://github.com/CZL-Homelab/FaderWeave/actions/workflows/checks.yml/badge.svg?branch=main" alt="FaderWeave checks"></a>
  <a href="https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev"><img src="https://img.shields.io/badge/preview-v0.10.0--dev-a99afa?style=flat" alt="预览版 v0.10.0-dev"></a>
  <a href="https://nodejs.org/"><img src="https://img.shields.io/badge/Node.js-%E2%89%A522.14-65dfbb?style=flat" alt="Node.js 22.14+"></a>
  <a href="THIRD_PARTY_NOTICES.md"><img src="https://img.shields.io/badge/license-AGPLv3_%2B_GPLv3-7896b9?style=flat" alt="AGPL-3.0-only and GPL-3.0-only components"></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <strong>简体中文</strong>　 · 　<a href="https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev">下载预览版</a> · <a href="docs/architecture.md">技术设计</a> · <a href="https://github.com/CZL-Homelab/FaderWeave/discussions">社区讨论</a>
</p>

**织声台 · 一套混音，两种视图。** 麦克风和播放器各占一个推子，可以一起送进通话，也可以只让音乐进入耳机。按下麦克风静音，再切到节点图，就能看见哪一路仍通往通话总线。

**[开发宗旨](docs/principles.zh-CN.md) · 性能优先，优化到家，稳定不炸，功能全面。** 以 7×24 小时常驻为设计目标，给游戏和工作留足资源，忙时也要听得清、控得住。

![桌面版静音试运行，四路合成信号、两条内存总线，以及右侧的电平历史和输入处理](docs/images/studio-zh.png)

**0.11 开发分支** ｜ [单层音频画布](docs/node-studio.zh-CN.md)采用熟悉的 ComfyUI 手势，支持原位参数、框选分组和批量旁路。调音台可紧凑显示、隐藏空闲通道。Windows 另有[本地与 HTTPS 媒体输入](docs/media.md)。[开发路线图](docs/sound-and-routing.zh-CN.md)列出下一批交互与实机验收项。

## 快速上手

### Windows 桌面预览版 · v0.10.0-dev

**[下载织声台 · Windows 11 x64](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/FaderWeave-0.10.0-dev-preview-x64-622012bd.zip)** · [SHA-256 校验文件](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/SHA256SUMS.txt) · [对应源码](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.10.0-dev/FaderWeave-0.10.0-dev-source-622012bd.zip)

此预览版**尚未签名**。先[核对 ZIP 的 SHA-256](docs/desktop.md#download-and-verify)，完整解压后双击 `FaderWeave.exe`。桌面版需要 WebView2 运行时，支持 **8 路输入 × 8 路输出**、48 kHz 立体声混音，无需安装 Node 或 Hydra。也可[从源码构建](docs/desktop.md#build-and-launch)。

点右上角 **?（使用说明与版本）** 查看[当前版本](package.json)、构建渠道和来源提交。「开发版」「预览版」「本地定制版」分别标明构建用途。若显示本地修改，提交号仅代表修改前的基线。归档来源只标明导出时的提交，来源缺失时显示「未知」。上方下载的程序应显示「预览版」，来源提交以 `622012bd` 开头。

启动时音频保持关闭。建议先点 **静音试运行**。要使用真实声音，进入 **音频设备** 手动分配输入和播放设备，接通 **A1**，点 **启动混音** 核对后确认。窗口内按 <kbd>F8</kbd> 停止。应用捕获会保留原来的播放，通话软件接收混音需要已有的虚拟线缆或其他录音端点。[中文快速上手](docs/desktop-quickstart.txt)。

**使用 Linux？** 可以[试用早期的 PipeWire 版](docs/linux.zh-CN.md)，从源码构建，或打成 deb、rpm、AppImage。

**使用 Mac？** 可以[试用早期的 Core Audio 版](docs/macos.zh-CN.md)，只提供源码，需自行构建。

#### 在连线上插入效果

点 **采访演练 → 效果图**，选择一路发送，在左下套用「并行 · 干声与饱和」。点一条连线再添加效果，或从输出圆点拖到输入圆点。右侧可改参数、调整前后顺序和旁路。**A 原声 / B 处理** 可快速比较。演练在内存中运行，停止即恢复原稿。要保留修改，请在普通调音台编辑并保存场景。0.10 预览版内置 26 种处理器和 11 套模板。双抽头回声和短卷积可以用在发送或总线上。[节点操作与限制](docs/node-studio.zh-CN.md)

![独立发送上的并行房间混响和双轴参数面板](docs/images/effects-zh.png)

要录一路总线，在左上选 **A2**，点 **录音机**。确认新的本地文件才会录制。[录音步骤与限制](docs/node-studio.zh-CN.md)

**比较混音** · 在采访演练里查看[节目响度和真峰值](docs/programme-meter.zh-CN.md)，[同响度比较合成片段](docs/audition.zh-CN.md)，或[分别预览各位听众的混音](docs/listener-submix.zh-CN.md)。[人声触发音乐闪避](docs/music-ducking.zh-CN.md)只处理该听众的 B 路合成副本，可选全频或 [500 Hz 动态均衡](docs/dynamic-eq.zh-CN.md)。演练不出声，不改变实时混音和录音。[音质与路由路线图](docs/sound-and-routing.zh-CN.md)

[路由与现场控制](docs/routing-controls.zh-CN.md) · 查找声音中断位置、跟随重启的应用、按住说话、只恢复所选电平和对齐输出。

#### 用副屏控制一场采访

在停机状态点 **采访演练**。五路合成信号模拟主持人主麦、手机、平板、OBS 回传与播放器。把 **副屏控制** 拖到旁边的屏幕，点星号把嘉宾手机和 A2 节目总线放进 **常用**。静音嘉宾，观察节点图中其他三路节目源是否仍接通。按 <kbd>F8</kbd> 恢复原稿。

![采访演练中单独静音嘉宾手机，节点图显示受影响的三条发送](docs/images/interview-zh.png)

滚轮缩放，拖动空白处平移，点选连线可调发送电平。**仅看所选** 只筛选显示。副屏控制窗和混音引擎运行在同一台电脑上。

**自选悬浮窗** · 混音或演练时，在选中通道的详情中点「添加到悬浮窗」，或打开 **副屏控制 → 悬浮窗 → 会议 → 编辑**。麦克风静音、按 1 dB 调节的增益控件，可以搭配双声道电平、削波风险、路径、发送、效果链、录音时长、快捷键状态和引擎负载。点「完成」保存。效果参数卡上的「定位」可直接返回原节点。Windows 版还可[置顶、切换紧凑模式或从托盘找回小窗](docs/quick-panel.zh-CN.md)。展开副屏后点「打开副屏 2」，即可使用另一套独立布局和锁定设置。

在语言按钮旁打开「外观」，可以[预览四套主题、自定义强调色或分别设置系统明暗配色](docs/themes.zh-CN.md)。在主题卡片上按 Enter 确认，Esc 取消。副屏默认跟随 Studio，点副屏上的调色板可单独换色或恢复「跟随主窗口」。手机在页面底部单独选择内置主题。

#### 全屏游戏时，用手机控制混音

<img src="docs/images/phone-zh.png" width="270" align="right" alt="手机上的合成通道，电话连线只读，片头音乐已静音">

用 Node 24 运行 **Start-Remote.cmd**。直接回车只在本机演练。选 **2** 进入局域网模式，选择私有 IPv4 网卡，提供手机信任的 HTTPS 证书和对应私钥路径。[手机配对指南](docs/remote.zh-CN.md)

在电脑上点 **采访演练 → 手机 → 生成配对码**，用手机扫码，核对两端的六位数字，逐路勾选允许调节的通道。把主麦、游戏和节目总线固定到「常用」，就能看电平、切换静音或按 1 dB 步进调音。仅在生成邀请后才开始监听，停止混音即撤销全部权限。

- [Web 与 Android 控制 API](docs/control-api.md) · [OpenAPI 3.1](docs/control-api.openapi.json)
- [音频节点工作流](docs/node-studio.zh-CN.md)借鉴 ComfyUI，支持按发送和输出总线独立编排效果、混音和便签
- [多设备路线图](docs/multi-device.zh-CN.md)涵盖 Android 和网络麦克风

<br clear="right">

#### 迁移 Voicemeeter 预设

1. 先保存当前场景并停止混音。点 **导入 XML**，可单独选择混音设置或 `MacroButtonConfig.xml`，也可同时选择两份文件。核对预览后再确认替换草稿。仅导入按钮时只替换按钮组。
2. 用 **静音试运行** 检查导入的混音，打开 **宏按钮** 核对可用动作和快捷键。停止试运行即可恢复原稿。
3. 核对设备匹配结果，手动补齐其余分配，复核发送，按 <kbd>Ctrl</kbd> + <kbd>S</kbd> 保存场景。导入在本机完成，默认保持停机，也不会自动保存。

导入以 Potato 的 8 × 8 布局为主。切换前请查看[支持的设置和按钮动作](docs/desktop.md#import-voicemeeter-xml)。织声台不提供虚拟驱动、VBAN 或专有效果器。

#### 在后台混音

快捷键默认仅在织声台窗口内生效。要在其他应用中使用某个按钮，请在导入预览或 **宏按钮** 面板为它开启 **全局**，再保存场景。混音或静音试运行期间，检查按钮是否显示 **已生效**。如提示 **已占用**，先在原软件释放该组合键再点 **重试**，或直接换键。

**Windows 0.10** · **−** 最小化到任务栏，**×** 收到常驻托盘。混音和正在进行的录音会继续。左键托盘图标恢复，右键可停止或退出。窗口内按 <kbd>F8</kbd> 急停。[旧版 0.9 下载包](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.9.0-dev)仍是最小化到托盘、关闭即退出。[全局快捷键和托盘静音](docs/desktop.md#global-shortcuts-and-the-system-tray)

点调音台通道或节点上的设备名，运行中也能浏览、筛选、预选和核对。Windows 下选「核对热切换」可保留原接线、效果和快捷键，其他通道继续混音。普通重绑会停机并清除相关接线。[信号链](docs/routing-controls.zh-CN.md)可对比原始、门前、处理后和总线电平，并分别读取 Windows 输入与输出静音状态。

### 浏览器预览版 · v0.1.0

[早期浏览器版本](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0)仅包含离线演示和浏览器工具。

| 下载 | 如何使用 |
| --- | --- |
| **[Windows 压缩包 · v0.1.0](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.1.0/FaderWeave-0.1.0-Windows.zip)** | 解压整个目录，双击 `Start-Demo.cmd`。包内还有实时模式启动器、完整源码和许可证。 |
| [单文件离线演示](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.1.0/FaderWeave-Demo.html) | 保存 HTML，用 Chrome 或 Edge 打开。无需安装 Node 或 Hydra。 |
| [SHA-256 校验文件](https://github.com/CZL-Homelab/FaderWeave/releases/download/v0.1.0/SHA256SUMS.txt) | 可用 [PowerShell](docs/releasing.md#publish-deliberately) 核对下载文件的摘要。 |

**预览版说明**　离线演示只模拟电平，不采集或播放声音。实时模式只读连接独立安装的 Hydra Mixer，实际混音操作留在 Hydra 中。界面右上角可切换中英文。

### 在离线演示里跟着一条声音走

1. 选择 **分享音乐**，静音 **麦克风**，然后选中 **V1 · 通话混音**。右侧的总线输入里还剩音乐。
2. 按 <kbd>2</kbd> 进入 **节点图**。麦克风路径变为虚线。点击节点可追踪发送，拖动节点可以重新布局。
3. 打开 **路由矩阵**，将 **对方语音** 接回 **V1**，观察回声提醒。撤销这次操作，按 <kbd>1</kbd> 回到调音台。

![静音前的节点图，音乐同时通向 V1 和 H1，对方语音只进入耳机监听](docs/images/graph-zh.png)

## 连接本机 Hydra Mixer

桌面版停止本机混音后，点 **Hydra** 即可只读接入本机 [Hydra Mixer v0.8.8](https://github.com/TicT4x/Hydra-Mixer/tree/8e4438a8e7773477827421d7fd02f50e1510835e)。如需用独立的浏览器启动器，推荐安装 [Node.js](https://nodejs.org/) 24，最低版本为 22.14。两个入口均无法修改 Hydra。

1. 在 Hydra 打开 **Tools → Dashboards**。保持局域网 Remote 关闭，在 **Settings → Remote** 查看八位访问码。
2. 双击 **Start-Hydra.cmd**，在本机终端输入访问码。输入不会回显，请勿分享完整的启动链接。
3. 在 Hydra 中移动推子，观察两个视图同步变化。退出时在启动终端按 <kbd>Ctrl</kbd> + <kbd>C</kbd>。

> [!WARNING]
> **需要确认隐私静音时，请在接收端核实。** Hydra 的独听可能覆盖单路静音，织声台的本机混音则始终以静音为准。两者的输入表都可能显示静音前的电平。在 Hydra 移动通道后再召回场景，旧的发送可能落在其他音源上。看到 **总线输入有变化** 时，请打开路由矩阵核对。[查看实测案例](docs/architecture.md#slot-identity-and-scene-changes)。

<details>
<summary><strong>从源码运行或使用自定义 Hydra 端口</strong></summary>

```sh
git clone https://github.com/CZL-Homelab/FaderWeave.git
cd FaderWeave
node start.mjs --open
```

| 命令 | 用途 |
| --- | --- |
| `node start.mjs --hydra --open` | 只读连接本机默认端口 6981。 |
| `node start.mjs --hydra --hydra-port 7001 --open` | 使用其他端口，将 7001 改为实际值。 |
| `npm run build:demo` | 生成 `dist/FaderWeave-Demo.html`。 |
| `npm run check` | 在 Git 工作副本中检查源码并运行 Node 测试。 |

</details>

## 探索与参与

- **[MCP 工具](docs/mcp.md)**　查询匿名化的通道设置、路由与电平。实时接入默认关闭。
- **[验证方法](docs/verification.md)**　Windows 测试程序已用合成输入验证上游音频处理与 Remote 通信。实际声卡、驱动变更和真实通话仍需[实机验收](docs/verification.md#hardware-checklist)。
- **[参与开发](CONTRIBUTING.md)**　查阅[模块及测试指南](AGENTS.md)、[后续计划](docs/architecture.md#next-milestones)和[更新记录](CHANGELOG.md)。欢迎用中文参与。
- **[Issue 登记与标签规范](docs/feedback-register.md)**　查找已有反馈、选择表单，了解编号、分类及排期规则。
- **[获取帮助](SUPPORT.md)**　可[提交普通问题](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose)，也可[私密报告安全漏洞](SECURITY.md)。

## 致谢与许可

桌面版使用织声台自己的混音引擎。可选的只读观察器兼容 **Til** 开发的 [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer) Remote 协议。节点布局、路径查找和连线动画算法改编自 **Patrick Desjardins** 开发的 [AudioRouter](https://github.com/MrDesjardins/audiorouter)。感谢两个项目的贡献者。织声台独立维护。

除另有标注外，原创部分采用 [AGPL-3.0-only](LICENSE)。三个改编模块保留 [GPL-3.0-only](LICENSES/GPL-3.0-only.txt)。详见[版权声明和改动清单](THIRD_PARTY_NOTICES.md)及[上游版本记录](third_party/upstreams.json)。
