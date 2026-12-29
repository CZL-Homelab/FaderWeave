# Linux 版织声台

[首页](../README.zh-CN.md) · [English](linux.md) · [信号路径](architecture.md#platform-backends) · [测试](verification.md#linux-checks)

这是基于 PipeWire 和 Qt 的早期版本。支持 8 路输入 × 8 路输出、48 kHz，混音器、效果、场景和录音机与 Windows 版相同。自动测试只使用虚拟设备，实际试过的桌面和设备还不多，初次使用请先调低耳机音量。

在 Linux 上打开 **副屏控制 → 悬浮窗**，可以[编辑布局](quick-panel.zh-CN.md)和锁定控制。内置置顶、紧凑模式和托盘找回目前仅限 Windows 版。

## 安装包

目前还没有发布 Linux 安装包。可以[自己打包](#打包)，也可以[从源码构建](#构建)。都需要 64 位 x86 电脑、PipeWire 1.0 以上和 WirePlumber。

| 格式 | 测试过的系统 | 安装或运行 |
| --- | --- | --- |
| deb | Debian 13、Ubuntu 26.04 | `sudo apt install ./faderweave_*.deb` |
| rpm | Fedora 44 和 45 | `sudo dnf install ./faderweave-*.rpm` |
| AppImage | Ubuntu 24.04、Debian 13、Fedora 45 | `chmod +x FaderWeave-*.AppImage` 后直接打开 |

系统合适时优先选 deb 或 rpm。它们使用发行版自带的 Qt，安全更新也随系统走。AppImage 自带 Qt 和 Chromium，只有换新的 AppImage 才会更新。它不添加应用菜单入口，允许全局快捷键时，桌面可能无法显示或记住织声台的名称。

安装包没有签名，请用 `SHA256SUMS.txt` 核对。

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

### 打包

准备好 Node 24 和 Podman，在干净的 Git 检出里运行下面的命令。脚本会下载构建系统，在容器里打包，并在上表的每个系统里运行隐藏自检，不会在你的电脑上安装任何东西。

```sh
node scripts/package-linux.mjs            # 三种都打
node scripts/package-linux.mjs deb        # 只打一种
```

生成的文件在 `dist/linux/`，附带对应源码和校验值。

## 使用

启动时音频保持关闭。建议先点 **静音试运行**。要使用真实声音，进入 **音频设备** 分配输入和播放设备，接通发送，点 **启动混音** 核对后确认。在任一窗口按 <kbd>F8</kbd> 停止。

- **应用**只在播放时出现。同一程序的多路播放会分别列出，原有播放仍会继续。
- **虚拟麦克风**：创建或选择一个虚拟输出，把总线送过去，再在通话软件里选用它的监听源。织声台不会创建虚拟设备。
- **最小化**后继续混音，托盘图标可停止混音、停止录音或退出。如果只有一个全局按钮用来切换某路输入的静音，托盘菜单也能切换它。关闭窗口即退出。GNOME 需要扩展才能显示托盘图标，Ubuntu 已自带。
- **全局快捷键**：在「宏按钮」里为按钮开启「全局」。首次启动混音或静音试运行时，桌面会询问是否允许，可能还能换一个按键。织声台显示的是自己设置里的按键，全局按键请在系统的快捷键设置里修改。按钮显示「未启用」时，点「重试」或到系统设置里分配按键。快捷键只在混音或试运行期间有效。
- **睡眠**前会停止音频，唤醒后需要手动启动。
- **录音**只在本地文件夹新建 WAV 文件，不覆盖已有文件，也不写入网络驱动器。

织声台只打开你核对过的设备。设备消失时混音停止，不会改用其他设备，也不会修改系统默认设备。

场景保存在 `~/.local/share/FaderWeave`。

全局快捷键需要桌面支持 GlobalShortcuts 门户，例如 KDE Plasma 6 或 GNOME 48。其他桌面会隐藏这个选项，快捷键仍可在织声台窗口内使用。请安装 deb 或 rpm，或按上文运行 `cmake --install`，桌面才能显示并记住织声台的名称。

## 暂不支持

手机遥控和 Hydra 只读接入。
