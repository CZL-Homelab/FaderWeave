# Windows 混音会话开销与长稳验收

[English](session-cost.md) · [验证入口](verification.md#desktop-checks) · [工程目标](principles.zh-CN.md)

[可选基准程序](../tests/desktop/session_bench.cpp)把 Studio 原生桥接到两路合成输入和两路内存输出。每路输出只接收一组已知立体声信号。程序不打开麦克风、不扫描系统端点，也不控制正在使用的织声台。预热后检查每块末帧。采样不符、前台无电平、隐藏仍发电平、意外停止或停止后仍有轮询，都会判为失败。

## 短时对照

在两个干净源码目录中分别生成 Windows x64 Release 版本。默认构建和 CTest 都不会自动运行这个程序。每次只跑一个进程。

```powershell
cmake -S apps/windows -B .private/session-cost -A x64 -DFW_DESKTOP=OFF
cmake --build .private/session-cost --config Release --parallel 1 --target fw_session_bench
$bench = '.private/session-cost/Release/fw_session_bench.exe'
& $bench --phase-seconds 2
& $bench --phase-seconds 2 --no-exchange
& $bench --phase-seconds 2 --batch
```

三行结果依次对应前台、隐藏和恢复前台。由原生桥决定轮询周期。默认模拟后端支持热切换，测量期间不换口。加 `--no-exchange` 模拟不支持此能力的后端。默认使用进程内计时器，每块前等待 10 毫秒。`--batch` 每次等待后连续处理 16 块，单阶段最长 5 秒，只用于分摊唤醒成本、比较调度开销。

保持编译参数、电源模式、输入和路由一致。旧版和新版按正反顺序交替执行，至少五轮，按相同模式比较各轮中位数和范围。共享桌面上的单次波动很容易改变结论。

- `cycles_per_block` 统计整个测试进程的每块 CPU 周期，包括桥接轮询。Windows 的 CPU 时间计数精度有限，短测尤其明显。周期会受调度和处理器影响，两者都不能直接换算成安装版整机 CPU 占用率。
- 每块 480 帧，48 kHz。耗时只计两次等待之间的处理。直方图精度 0.25 微秒，封顶 10 毫秒，另记实际最大值和达到或超过 10 毫秒的块数。每输出每块抽查一帧，连续性另见[逐帧换口测试](../tests/desktop/swap_tests.cpp)。
- 观察三阶段专用内存、工作集字节数、句柄数，以及启动前和停止后的句柄数。隐藏时应无电平推送。合成进程不含 WebView 绘制、驱动和物理端的声音。

## 隔离环境的长期与游戏验收

使用没有活动用户会话的独立测试机。先跑每阶段 600 秒，合计约 30 分钟。24 小时用每阶段 28,800 秒，七天用 201,600 秒。每分钟从标准错误输出读取阶段已运行时间、专用内存、工作集、句柄数和累计 CPU 时间，单独保存，和 CSV 分开。按相同阶段比较预热后的数据，持续增长要复测。原始记录只存本地，报告实际运行时长，中断后重新计时。

并行负载验收选本地游戏的固定场景或相同编译任务，分别单跑、与旧版并跑、与新版并跑。保持分辨率、画质、电源策略和帧率上限相同。分开测试偏 CPU 和偏 GPU 的场景。比较帧时间 P99、编译总时长、音频超期块和静音响应。在隔离机另计桌面程序完整进程树、GPU、磁盘写入、线程数与唤醒次数。仅凭合成结果无法判断真实掉音、游戏帧时间和长期稳定性。
