# Sparse routing in memory · 稀疏路由离线试验

[Roadmap](sound-and-routing.md) · [中文路线图](sound-and-routing.zh-CN.md) · [Model](../tests/research/sparse-router.mjs) · [Capacity tests](../tests/sparse-routing-capacity.test.mjs) · [Studio comparison](../tests/sparse-routing-studio.test.mjs)

**Test fixtures only.** Production Studio retains [8 inputs, 8 outputs and 24 scenes](../packages/routes/studio.mjs). These fixtures configure synthetic sends in memory. They open no endpoints, render no samples and grant no access to media or recording. They do not estimate how many hardware channels a machine can mix.

**边界**　生产仍为 8 入 8 出。模型在测试目录中，仅比较合成路由、门控和回退。没有改变场景、设备绑定、效果或录音格式。下表中的数字不代表音频通道实测、端到端延迟或听感。

## Reproduce

Run from the checkout with Node 24. The [benchmark](../tests/sparse-routing.bench.mjs) is optional. CI checks the results of operations independently of machine speed.

```sh
node --test --test-concurrency=1 tests/sparse-routing-capacity.test.mjs tests/sparse-routing-studio.test.mjs
node --expose-gc tests/sparse-routing.bench.mjs
```

### Limits and recovery

- Channel IDs increase within a draft and survive display changes. A bounded log retains the most recent removals up to one full roster. The next serial prevents reuse even after the log fills. Synthetic binding text conveys no device identity or authorization.
- Each input can have one send to a given output. A batch checks direction, duplicates, gain and fan-in on a private copy. The whole proposal becomes one revision. If the final connection fails, the old plan still accepts mute, stop and a smaller valid batch. Nothing silently trims the mix.
- The initial state is stopped. Route undo restores only sends. It preserves newer mute, stop, names, ordering and the next ID. Changed endpoints or bindings block undo without consuming history. Complete frozen snapshots serve as offline comparison data only. Restore validates both missing and surplus fan-in entries against the edge list.
- The 8 × 8 comparison assigns synthetic probes, unity input and bus gains, centered pan and no inserts or solo. It compares all 64 send multipliers on both sides and the reasons from Studio's own route traversal. Studio stops outside its plan, so the model's stop gate is checked separately. No test maps Hydra solo behavior to Studio.

批量改线遇到重复、方向错误、悬空端点或超出预算时整批拒绝。旧方案可继续静音和停止，缩小提案后可重试。撤销仅恢复接线，不会恢复之后已关闭的输入或输出。通道被替换或重新绑定时拒绝撤销，保留历史记录。

### Capacity and timings

Both workloads use N inputs, N outputs and 8N sends. The benchmark identifies each row by `pattern`. It compares the sorted single-edit and batch edge tables in every pair.

- `concentrated` connects the first eight inputs to every output. The table below records the original run with this pattern.
- `rotating-eight` feeds output j from inputs (j + k) modulo N for k from 0 to 7. Each input feeds exactly eight outputs, including the wrap at zero. Muting the last input closes its sends to the last eight outputs. Each of these outputs retains seven open sends. Unmuting restores the original levels.

四档轮转负载分别包含 128、256、512 和 1,024 条发送，所有输入参与。最后一个输入静音只关闭它自己的八条发送。测试比较配置和门控，计时包含主机调度等待，不能推断原生音频性能。

Fan-in 8 is an experiment parameter. Each row shows the median of five builds and five summary sweeps, in milliseconds. The range is for batch builds. Snapshot size is UTF-8 JSON for the running batch plan.

| Inputs × outputs | Sends | Undo depth | Single edits | One batch | Batch range | Sweep | Snapshot bytes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 16 × 16 | 128 | 4 | 1.103 | 0.155 | 0.139–0.161 | 0.033 | 11,081 |
| 32 × 32 | 256 | 6 | 4.566 | 0.220 | 0.199–0.733 | 0.048 | 21,962 |
| 64 × 64 | 512 | 8 | 16.311 | 0.427 | 0.356–0.477 | 0.085 | 44,275 |
| 128 × 128 | 1,024 | 10 | 86.907 | 2.080 | 1.151–3.105 | 0.180 | 89,798 |

Fedora, 2027-01-01, Node 24.22.3, one CPU, 384 MiB cgroup, zero swap and 48 tasks maximum. The paired runs alternate order and request GC before each build. Whole-process peak RSS was 71,624 KiB. The 128-tier sweep ranged from 0.157 to 2.422 ms. Wall time depends on host contention.

Each build includes channel creation and request generation. Each single edit copies its table and rebuilds the channel index. A batch does so once. Both paths validate each requested send and must produce identical sorted edges. The edge counter counts explicit lookups, excluding copies. A summary visits the configured sends once. It does not sort or render a display. No dense or real-time DSP benchmark was run.

The model adapts research checkpoint `6182d0a` under tests. The original seven checks did not catch edits mutating a prior plan, output removal leaving an invalid snapshot, missing fan-in entries, inherited keys, unbounded removal history or truncation at whitespace. The expanded suite includes these cases. Production admission still requires native resource budgets, independent device review, mute and stop under load, and measured recovery on each host.
