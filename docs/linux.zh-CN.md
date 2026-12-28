# Linux 版织声台

[首页](../README.zh-CN.md) · [English](linux.md) · [信号路径](architecture.md#platform-backends) · [测试](verification.md#linux-checks)

这是基于 PipeWire 和 Qt 的早期源码版。支持 8 路输入 × 8 路输出、48 kHz，混音器、效果、场景、副屏控制和录音机与 Windows 版相同。自动测试只使用虚拟设备，实际试过的桌面和设备还不多，初次使用请先调低耳机音量。

## 构建

需要 PipeWire 1.0 以上和 WirePlumber、带 WebEngine 的 Qt 6.8 以上、CMake 3.24、支持 C++20 的编译器和 Node 24。Node 只在构建时使用。

```sh
# Fedora
sudo dnf install gcc-c++ cmake nodejs pipewire-devel wireplumber qt6-qtwebengine-devel

# Debian 或 Ubuntu
sudo apt install g++ cmake nodejs libpipewire-0.3-dev pipewire wireplumber qt6-webengine-dev
```

```sh
cmake -S apps/linux -B .private/linux -DCMAKE_BUILD_TYPE=Release
cmake --build .private/linux --parallel
ctest --test-dir .private/linux --output-on-failure
.private/linux/faderweave
```

要在当前用户的应用菜单里添加入口，运行 `cmake --install .private/linux --prefix ~/.local`。

## 使用

启动时音频保持关闭。建议先点 **静音试运行**。要使用真实声音，进入 **音频设备** 分配输入和播放设备，接通发送，点 **启动混音** 核对后确认。在任一窗口按 <kbd>F8</kbd> 停止。

- **应用**只在播放时出现。同一程序的多路播放会分别列出，原有播放仍会继续。
- **虚拟麦克风**：创建或选择一个虚拟输出，把总线送过去，再在通话软件里选用它的监听源。织声台不会创建虚拟设备。
- **最小化**后继续混音，托盘图标可停止混音、停止录音或退出。如果只有一个全局按钮用来切换某路输入的静音，托盘菜单也能切换它。关闭窗口即退出。GNOME 需要扩展才能显示托盘图标。
- **全局快捷键**：在「宏按钮」里为按钮开启「全局」。首次启动混音或静音试运行时，桌面会询问是否允许，可能还能换一个按键。织声台显示的是自己设置里的按键，全局按键请在系统的快捷键设置里修改。按钮显示「未启用」时，点「重试」或到系统设置里分配按键。快捷键只在混音或试运行期间有效。
- **睡眠**前会停止音频，唤醒后需要手动启动。
- **录音**只在本地文件夹新建 WAV 文件，不覆盖已有文件，也不写入网络驱动器。

织声台只打开你核对过的设备。设备消失时混音停止，不会改用其他设备，也不会修改系统默认设备。

场景保存在 `~/.local/share/FaderWeave`。

全局快捷键需要桌面支持 GlobalShortcuts 门户，例如 KDE Plasma 6 或 GNOME 48。其他桌面会隐藏这个选项，快捷键仍可在织声台窗口内使用。请按上文运行 `cmake --install`，桌面才能显示并记住织声台的名称。

## 暂不支持

手机遥控、Hydra 只读接入和现成安装包。
