# 主题与外观

[English](themes.md) · [自选悬浮窗](quick-panel.zh-CN.md) · [手机遥控](remote.zh-CN.md) · [开发路线图](architecture.md#next-milestones)

**0.9 之后的设计提案，尚未排期。** 白天在窗边剪音频，选「晴昼」。晚上开游戏，主界面换成「暖夜」，屏幕角落的麦克风小窗可以单独用「高对比度」。每次换色，推子都留在原位，静音和录音状态保持不变。

![主题选择器概念图。四张卡片显示相同的电平和静音键，下方路由图用虚线标出静音的主麦，实线连接伴奏、均衡器和节目输出。](images/themes-zh.png)

*图中使用模拟数据。正常、过载和离线按钮用于比较配色。实际混音时，状态只由引擎和连接报告。*

## 怎样快速切换

- 从工具栏的「外观」直接打开选择器，或从「设置 → 外观」进入。每张卡片都用同一组峰值读数、电平表和静音状态展示效果。点选即应用，提供「撤销」和「恢复默认」。
- 键盘焦点在选择器内时，用方向键预览，按 Enter 保存，按 Esc 或点到外面放弃预览。预览期间只改变当前窗口，确认后才同步其他窗口。焦点回到原控件。参考 [VS Code 的主题预览](https://code.visualstudio.com/docs/configure/themes)。
- 首批提供**石墨**（沿用当前深色，升级默认）、**晴昼**（浅色）、**暖夜**（暖色深底）和**高对比度**（强化边界和文字）。「跟随系统」单独开关，默认系统浅色时用晴昼，深色时用石墨。后续可为两种模式各选一套。参考 [Ableton Live 的外观设置](https://www.ableton.com/en/live-manual/12/first-steps/)。

| 使用位置 | 记住什么 |
| --- | --- |
| Studio 和副屏控制 | 共用本机已确认的选择。重启时在界面出现前恢复，切换混音场景不会换主题。 |
| [自选悬浮窗](quick-panel.zh-CN.md) | 默认继承 Studio。允许单独选主题，随时恢复继承。保持尺寸、位置、置顶和锁定。 |
| 手机浏览器及未来的 Android 客户端 | 首次跟随该设备的系统设置。每台设备独立保存，换色无需配对，也不向电脑发送控制指令。 |

## 换色后还能一眼读懂

- 换强调色只影响选中项等界面元素。静音要有划线麦克风和文字，路由阻断用虚线，削波要有峰值和警示，录音要有标记和时长。掉线清除实时读数并显示「离线」，避免把旧电平或零值当成现场状态。[颜色之外的提示](https://www.w3.org/WAI/WCAG22/Understanding/use-of-color.html)同样适用于自定义主题。
- Windows [强制颜色](https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/forced-colors)优先于所有主题，保留用户原选择以便退出时恢复。按钮、焦点边框、图标和连线使用系统颜色，仍以线型区分通断。保留键盘操作和减少动态效果设置。
- 目标为[普通文字至少 4.5∶1，大字至少 3∶1](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html)，[识别控件和图形所需的边界至少 3∶1](https://www.w3.org/WAI/WCAG22/Understanding/non-text-contrast.html)。按实际相邻背景检查常态、选中、悬停和焦点。配对二维码保留独立的深浅色与留白。

## 落地顺序

1. **先打通内置主题。** 从[混音台样式](../apps/console/style.css)和 [Studio](../apps/studio/studio.css) 提取背景、文字、焦点、路由、电平区段和告警等共用 CSS 变量。覆盖 SVG、效果器曲线和录音指示，再接入[副屏](../apps/studio/deck.css)和[手机](../apps/remote/phone.css)。将资源纳入桌面打包与离线演示。
2. **再验证系统联动。** 用 [prefers-color-scheme](https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-color-scheme) 的变化事件响应系统切换，避免轮询。[WebView2 的颜色偏好](https://learn.microsoft.com/en-us/microsoft-edge/webview2/reference/win32/icorewebview2profile)影响同一配置下的多个视图，因此单窗选择只作用于该视图。单独检查 [Windows 标题栏](https://learn.microsoft.com/en-us/windows/apps/desktop/modernize/ui/apply-windows-themes)、菜单、启动闪色和浏览器工具栏。
3. **最后开放自定义。** 先允许改强调色，再支持本机导入、预览和导出带版本号的 JSON 调色板，参考 [OBS 的自定义主题管理](https://obsproject.com/kb/themes-guide)。限制文件大小和名称长度，颜色字段仅接受预定义键名和颜色字面量。拒绝未知版本、额外字段、低对比度组合、脚本、样式和外部资源。确认前保留原主题，加载失败恢复上次有效选择，必要时回到石墨。导出只含主题数据。

## 怎样验收

- 用同一组模拟状态对照中英文界面。检查窄窗口、键盘取消、预览期间系统切换明暗、强制颜色、重启恢复和导入无效文件。
- 用模拟信号连续换色，要求不重载窗口、不重建音频图、不新增网络请求。对比切换前后的输出样本、静音、增益、路由、快捷键、录音连续性及配对状态。记录空闲 CPU、内存和切换耗时。
