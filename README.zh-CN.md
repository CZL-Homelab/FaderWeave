# <img src="apps/console/mark.svg" width="34" alt=""> FaderWeave · 织声台

**一套混音，两种视图。** 在调音台上拉推子，在节点图里看清每一路声音会送到哪里。

[English](README.md) · [技术设计](docs/architecture.md) · [MCP 只读接入](docs/mcp.md) · [验证方法](docs/verification.md) · [上游与许可](THIRD_PARTY_NOTICES.md)

织声台是一款面向 Windows 的开源混音工具。想知道麦克风静音后，通话里的朋友还能不能听到分享的音乐？选中通话总线，就能看到有哪些输入接通，哪些被静音、推子或独听挡住。

**0.1.0** 提供可交互的离线演示，也能只读连接 Til 开发的 [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer)。节点布局、路径查找和连线动画的算法改编自 Patrick Desjardins 开发的 [AudioRouter](https://github.com/MrDesjardins/audiorouter)。

![演示调音台，四路输入、两条总线和麦克风峰值详情](docs/images/mixer-zh.png)

## 一分钟上手

1. [下载源码压缩包](https://github.com/CZL-Homelab/FaderWeave/archive/refs/heads/main.zip)并解压，或克隆仓库。推荐使用 [Node.js](https://nodejs.org/) 24，最低版本 22.14。运行时无需安装 npm 依赖。
2. 在 Windows 上双击 **Start-Demo.cmd**。也可以在项目目录执行 `node start.mjs`，打开终端给出的本机链接。
3. 在左上角选 **分享音乐**，点麦克风的 **静音**，再选 **V1 · 通话混音**。右侧的总线输入中只剩音乐。
4. 按 **2** 进入 **节点图**。麦克风的发送变为虚线，音乐仍连到耳机和通话。可以拖动节点、自动排列，或用 **路由矩阵** 一次查看全部发送。按 **1** 回到调音台。

演示使用模拟电平，不采集或播放声音。双击推子回到 0 dB，编辑可以撤销，刷新页面恢复初始状态。试试 **独听与静音冲突** 场景，看看这两个开关同时打开时会发生什么。

**想直接打开一个文件？** 在项目目录执行 `node scripts/build-demo.mjs`，用浏览器打开 `dist/FaderWeave-Demo.html`。模拟器和两份许可证都已嵌入文件，可以离线使用。如需关闭本地服务，在启动终端按 **Ctrl+C**。

![分享音乐时的节点图，麦克风和音乐送往 V1，游戏、音乐和对方语音送往耳机](docs/images/graph-zh.png)

## 连接本机 Hydra Mixer

请单独安装 Hydra Mixer。首版按 [v0.8.8](https://github.com/TicT4x/Hydra-Mixer/tree/8e4438a8e7773477827421d7fd02f50e1510835e) 的 Remote 协议开发。织声台不附带音频驱动，也不会写入混音设置。

1. 在 Hydra 打开 **Tools → Dashboards**，让本机监听服务启动。保持局域网 Remote 关闭。在 **Settings → Remote** 查看八位访问码。
2. 双击 **Start-Hydra.cmd**，或执行 `node start.mjs --hydra --open`。Hydra 默认端口为 6981，如有修改，在命令末尾加上 `--hydra-port 7001` 并替换为实际端口。
3. 在本机终端输入访问码，输入时不会回显。请保管好终端里的完整链接。在 Hydra 里调整混音，织声台的两个视图会同步更新。退出时在终端按 **Ctrl+C**。

> **需要确保别人听不到麦克风时，请在接收端确认。** 已测试的 Hydra 引擎中，独听可能覆盖单路静音。电平也可能取自静音前。连线状态、指示灯和设备名称都不足以证明对方听到了什么。重新连接、切换音源或遇到重复来源时，请在 Hydra 核对，再重新选择通道。

如果召回场景后出现 **总线输入有变化**，点提示里的路由矩阵核对发送。场景可能按槽位恢复路由，原来的槽位此时已经换成了另一个音源。[查看实测例子](docs/architecture.md#slot-identity-and-scene-changes)。

我们已用单独编译的上游 Remote 服务和音频处理代码跑过合成信号测试。实际声卡热插拔、驱动和真实通话仍需[实机验证](docs/verification.md#hardware-checklist)。可选的 [MCP 只读接口](docs/mcp.md)默认关闭。

## 参与开发

在 Git 工作副本中运行第一条命令即可完成源码检查和 Node 测试。后两条命令会安装浏览器测试依赖并调用本机的 Chrome 或 Edge。

```sh
npm run check
npm ci --ignore-scripts
npm run test:browser
```

继续阅读[技术设计与后续计划](docs/architecture.md)、[验证方法](docs/verification.md)和[贡献指南](CONTRIBUTING.md)。

## 上游与许可

感谢 **Til**、**Patrick Desjardins** 和两个项目的贡献者。织声台独立维护，与上游没有隶属关系，未获得上游官方背书。

| 项目 | 在织声台中的用途 | 许可 |
| --- | --- | --- |
| [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer) | 独立运行的音频引擎和 Remote 协议 | [上游 AGPL v3](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/LICENSE) |
| [AudioRouter](https://github.com/MrDesjardins/audiorouter) | 改编的三个节点图模块 | [GPL-3.0-only](LICENSES/GPL-3.0-only.txt) |

除另有标注外，织声台原创部分采用 [AGPL-3.0-only](LICENSE)。改编模块保留各自原许可。详见[版权声明和改动清单](THIRD_PARTY_NOTICES.md)及[上游版本记录](third_party/upstreams.json)。
