# macOS 版织声台

[首页](../README.zh-CN.md) · [English](macos.md) · [信号路径](architecture.md#platform-backends) · [测试](verification.md#macos-checks)

这是基于 Core Audio 和原生窗口的早期版本。支持 8 路输入 × 8 路输出、48 kHz，混音器、效果、场景和录音机与 Windows 版相同。自动测试只使用模拟设备，真实设备还几乎没有试过，初次使用请先调低耳机音量。

在 macOS 上打开 **副屏控制 → 悬浮窗**，可以[编辑布局](quick-panel.zh-CN.md)和锁定控制。内置置顶、紧凑模式和托盘找回目前仅限 Windows 版。

## 构建

macOS 版只提供源码，需自行构建。需要 macOS 14.2 以上、Xcode 命令行工具、CMake 3.24 和 Node 24。Node 只在构建时使用。

```sh
xcode-select --install
```

```sh
cmake -S apps/macos -B .private/macos -DCMAKE_BUILD_TYPE=Release
cmake --build .private/macos --parallel
ctest --test-dir .private/macos --output-on-failure
open .private/macos/FaderWeave.app
```

构建出的应用只为这台 Mac 签名。重新构建后，系统可能会再次询问权限。

## 使用

启动时音频保持关闭。建议先点 **静音试运行**。要使用真实声音，进入 **音频设备** 分配输入和播放设备，接通发送，点 **启动混音** 核对后确认。在任一窗口按 <kbd>F8</kbd> 或 <kbd>⌘</kbd><kbd>.</kbd> 停止。多数 Mac 键盘需同时按住 <kbd>fn</kbd> 才是 F8。

- **权限**：首次用麦克风启动混音时，系统会询问麦克风权限。采集应用或输出设备的声音时，系统会另外询问。如果拒绝后一项，系统不会报错，这些输入只有静音。两项都可在「系统设置 → 隐私与安全性」中修改。
- **应用**只在播放时出现，原有播放仍会继续。
- **虚拟麦克风**：把总线送到已安装虚拟声卡的播放端，再在通话软件里选用它的输入端。织声台不会安装虚拟声卡。
- **最小化**后继续混音，菜单栏图标可停止混音、停止录音或退出。如果只有一个全局按钮用来切换某路输入的静音，菜单也能切换它。关闭主窗口即退出。
- **全局快捷键**：在「宏按钮」里为按钮开启「全局」。只在混音或静音试运行期间有效。组合键被其他应用独占时会提示不可用。
- **睡眠**前会停止音频，唤醒后需要手动启动。
- **录音**只在本地磁盘新建 WAV 文件，不覆盖已有文件，也不写入网络驱动器。

织声台只打开你核对过的设备。设备消失时混音停止，不会改用其他设备，也不会修改系统设置。

## 暂不支持

手机遥控和 Hydra 只读接入。
