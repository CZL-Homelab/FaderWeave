# 媒体输入 · Media input

[桌面指南](desktop.md) · [Windows 实现](../apps/windows/audio/media.cpp) · [合成检查](../tests/desktop/media_tests.cpp)

## Windows 开发版

此功能在 v0.10.0-dev 之后加入源码。一个播放器占用一路输入，可以同时送到多个输出。

1. 停止混音后，从调音台或节点图点击输入的设备名，在「媒体输入」下选择「播放器 · 本地文件或 HTTPS」。也可在「音频设备」页选择。
2. 混音停止时，可打开「媒体输入」查看本地文件和 HTTPS 的审批方式与限制。此时不能选源或播放。接通需要的发送，核对监听音量、通话去向和录音，再确认启动混音。播放器初始为空，沿用该输入的推子、静音、独听和处理设置。
3. 点工具栏或通道详情中的「媒体输入」。在本机文件选择器中确认播放，或输入可信的 HTTPS 音频直链并在本机确认目标主机。音频进入该输入，经过发送和总线处理。录音仍然只取已批准总线的限幅后信号。
4. 暂停、继续或停止播放都不关闭混音。暂停或手动停止会立即清空相关效果历史，共用同一输出总线的其他声音也可能短暂丢失尾音。换曲前先停止播放。关闭面板或把主窗口收到托盘，播放仍会继续。窗口内按 F8 停止整个混音。

支持系统解码器可读的 WAV、MP3、FLAC 文件。网络音频须为单个直链文件，使用 HTTPS 默认端口，最多 32 MiB，60 秒内完整下载后在内存中播放。采用直接连接，不跟随跳转、登录、加载播放列表或持续直播。仅使用可信来源，服务器会看到请求和 IP 地址。场景只保存播放器位置和设置，不保存文件路径、网址和播放状态。副屏、宏和手机无法选择或播放文件。

## Windows development builds

This feature was added after v0.10.0-dev. One player occupies an input strip and can feed multiple buses.

1. Stop the mix. Click the device on an input strip or graph node, or open **Devices**. Select **Media input → Player · Local file or HTTPS**.
2. While stopped, open **Media input** to review the two source types, their limits and local approval steps. Selection and playback stay unavailable. Connect sends and check monitoring level, callers and recording destinations. Review and start the mix. The player starts empty.
3. Open **Media input** from the toolbar or input details. Choose a local file or enter a trusted direct HTTPS link and approve the host on the desktop. Normal gain, mute, solo, processing and send controls apply. A recording still takes its signal from the approved post-limiter bus.
4. Pause or resume playback. Pause and manual stop clear effect history immediately. Other sources sharing that bus can briefly lose their effect tails too. Stop playback before choosing another source. Closing the player or hiding Studio in the tray keeps playback running. **F8** in Studio stops the entire mix.

Windows system codecs decode WAV, MP3 and FLAC. A direct HTTPS file on port 443 must fit in 32 MiB and finish downloading to memory within 60 seconds. Studio connects directly without redirects, sign-in, playlist resolution or live streaming. The server receives the request and your IP address. Scenes keep the player assignment without paths, URLs or transport state. Pads, macros and phones cannot choose or play a file.

## Resource limits and checks

Studio 的[只读能力描述](../packages/routes/media-source.mjs)只含播放器类型、固定标识与两个入口开关。它不探测解码器，也不会启动下载。运行中会在本机检查直链的协议、长度、字符、域名、端口和文件路径。格式错误不发送请求，提示不回显链接。原生层只报告载入失败时，界面不会猜测具体原因。

The [desktop host](../apps/studio/host.mjs) advertises a fixed player ID, kind and two entry flags. Opening the panel performs no codec probe or download. During a mix, Studio checks the scheme, length, characters, host, port and file path locally. Invalid links never reach the approval dialog. The warning omits the link. A generic load failure from the host stays generic.

Selecting the input starts no decoder or download. Once approved, one worker owns the byte stream and system decoder. A bounded 16,384-frame stereo queue separates file and network IO from mixing. Backpressure waits on the decoder side. A paused producer waits for resume or cancellation. The pump takes up to 2,048 frames per turn. Natural end flushes output alignment and leaves shared bus effects intact. A time-based send can keep processing its tail for up to 60 seconds. Longer responses may be cut off.

Stopping playback closes the media path on the pump and requests cancellation. The downloader checks cancellation at most 50 ms between asynchronous waits. A stalled local filesystem or system codec can still delay worker cleanup. Shutdown releases the WASAPI streams before joining the decoder. With no player assigned, no media queue, timer or worker is created.

Use `node --test tests/media.test.mjs`, `npm run test:studio -- --media-only` and the Windows `media` CTest. These tests use a simulated desktop, generated tones or disposable synthetic samples and do not contact a network audio host. Live server compatibility, hardware latency and audible delivery need separate checks.
