# Issue registration and labels / Issue 登记与标签规范

**提交者**先搜索已有反馈，选择 [Issue 表单](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose)，用普通标题描述一件事。无需自己分配编号或申请标签权限。

**登记负责人**在同一条 Issue 上补齐编号和[分类标签](#标签分诊与分类)，提交后回读确认。通过网页、CLI、API 或代理登记都遵循同一规则。

**Reporters** search first and file one request per form with a plain title. **Maintainers** add the ID and labels on the original issue, then verify both. See the [English quick reference](#english-quick-reference).

GitHub Issues is the source of truth for feedback. The registration ID stays with the original report across releases and branches.

## 编号与标题

- 格式：`FW-YYMM-NNNN`，标题统一为 `[FW-YYMM-NNNN] 原标题`。例如 2027 年 1 月第一条为 `[FW-2701-0001] 示例反馈`。
- `YYMM` 为登记月份的两位年、两位月（团队统一按北京时间 UTC+8）；`NNNN` 为当月四位顺序号，从 `0001` 开始。新月重置为 `0001`；旧 Issue 不随月份变号。达到 `9999` 时暂停领号，由维护者统一调整规则。
- 编号属于反馈记录，不等于 GitHub 的 `#119` 等平台编号。用 Issue URL 或 GitHub # 进行原生引用，两种编号均可用于查找；登记号不可复用，包括已关闭、重复或撤回的 Issue。
- 既有未编号的 Issue 由维护者统一补号，只在标题前加入编号，保留原题、正文、评论、状态及原链接。使用原 Issue 而非为同一反馈重新开一条。

## 跨机器、多人领号

1. 先在 [GitHub Issues](https://github.com/CZL-Homelab/FaderWeave/issues) 检查同问题是否已登记，同时检索**已开和已关**的当月编号；检查标题和正文，不能只看当前本地工作树或未关闭列表。
2. 由当次登记负责人根据远端已使用的最大顺序号分配下一个编号。不可跳过并发核对：多个机器或成员同时登记时协调单一领号人、逐条登记。如果预分配编号已经占用，停止并重新核对；不能覆盖他人 Issue。
3. 使用现有 [Issue forms](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose) 或为原 Issue 补号后，立刻回读编号、标题、GitHub # 和链接，重新检查是否发生碰撞；若出现冲突由登记负责人协调保留原记录、更正新记录并说明，避免自动批量改名。
4. 正文区分需求、复现缺陷、实验与验收结果；登记不表示批准或完成开发。列出可验证条件、仍待验证项、版本和通用平台信息；不上传个人设备名、私有配置、访问凭据、会话原文、原始截图或音频。安全漏洞使用 [私密报告渠道](../SECURITY.md)。

## 标签分诊与分类

按 **类型 → 模块 → 功能 → 优先级 → 状态** 检查每条新 Issue。先看正文、验收条件和最新维护者决定，再核对[仓库标签](https://github.com/CZL-Homelab/FaderWeave/labels)。表单预填初始类型、`priority: untriaged` 和 `needs triage`。下拉选项只记录提交者的描述，登记负责人须核对类型、补齐模块和适用的功能标签。CLI 或 API 跳过表单时也要补齐。

| 维度 / Dimension | 登记规则 / Rule |
| --- | --- |
| 类型 / Type | 选一个主类型。有具体复现或已确认的缺陷用 `bug`，功能建议或实验用 `enhancement`，文档用 `documentation`，兼容性实测用 `compatibility`，可公开的安全维护用 `security`。未证实的需求不要标成缺陷。 |
| 模块 / Area | 至少一个。优先选最具体的 `area: …`，可按实际影响加 `UI`、`ci`、`release` 等。跨模块才多选。信息不足时保留待分诊并请提交者补充，避免猜测。 |
| 功能 / Topic | 有对应功能就加 `topic: …`，可多选。只标本次要验收的功能。没有匹配项时省略，不给远期设想提前打标。 |
| 优先级 / Priority | 恰好一个。默认 `priority: untriaged`。维护者明确高优先时替换为 `priority: high`。不推测 P0/P1 或交付日期。 |
| 状态 / Status | 登记时恰好一个。待分类或复现用 `needs triage`，维护者确认纳入后续安排且尚未开工时替换为 `status: queued`。排队不改变优先级。 |

### 模块和功能速查 / Label guide

| 标签 / Label | 用于 / Use for |
| --- | --- |
| `area: canvas` | 音频节点图及画布编辑 / Node graph and canvas editing |
| `area: presets` | 预设管理、切换和启动默认项 / Presets and startup selection |
| `area: rendering` | 界面绘制、视觉效果 / Rendering and visual effects |
| `area: tests` | 测试代码、数据或覆盖率本身的维护 / Test suite, fixtures and coverage |
| `area: mixer` | 通道条、电平表、检查器 / Channel strips, meters and inspector |
| `area: routing` | 路由矩阵、信号路径及连接规则 / Matrix, signal paths and routing rules |
| `area: hydra` · `area: mcp` | 分别用于 Hydra 集成与只读 MCP 检查 / Hydra integration or read-only MCP inspection |
| `UI` · `ci` · `release` | 分别用于界面交互、自动检查与构建、版本分发 / Interface, automation or distribution |
| `topic: import-export` | 文件交换、格式和校验 / File exchange, formats and validation |
| `topic: preview` | 应用变更前预览内容 / Preview before applying changes |
| `topic: wiring` | 节点端口、连线、断开和重接 / Ports, connections and rewiring |
| `topic: mixing` | 多路音频合并及输入控制 / Combining sources and controlling their inputs |
| `topic: static analysis` | 静态扫描结果的复核与维护 / Static analysis and scan review |

**补充标签 / Additional labels** 只在直接相关时添加。原型或可行性验证加 `experiment`，有延迟、帧耗时或资源开销目标时加 `performance`，键盘、读屏和减少动效等要求用 `accessibility`。保留仍然有效的兼容性、依赖及协作标签。不要给每个需要回归测试的功能都加 `area: tests`，也不要给所有硬件报告都加 `area: hydra`。

### 登记示例 / Examples

以下示例取自 2027 年 1 月 2 日的分类结果。实际进展以各 Issue 最新记录为准。

| 反馈 / Issue | 类型和模块 / Type and area | 功能和补充 / Topics and extras | 优先级和状态 / Priority and status |
| --- | --- | --- | --- |
| [#119 预设及工作流](https://github.com/CZL-Homelab/FaderWeave/issues/119) | `enhancement` `UI` `area: canvas` `area: presets` | `topic: import-export` `topic: preview` | `priority: untriaged` `needs triage` |
| [#120 连线与混音](https://github.com/CZL-Homelab/FaderWeave/issues/120) | `enhancement` `UI` `area: canvas` `area: routing` | `topic: wiring` `topic: mixing` | `priority: untriaged` `needs triage` |
| [#39 渲染实验](https://github.com/CZL-Homelab/FaderWeave/issues/39) | `enhancement` `UI` `area: rendering` | `experiment` `performance` `accessibility` | `priority: untriaged` `status: queued` |
| [#122 扫描复核](https://github.com/CZL-Homelab/FaderWeave/issues/122) | `security` `ci` `area: tests` | `topic: static analysis` | `priority: high` `status: queued` |

### 复核与交接 / Verification and handoff

1. 回读标题、登记号、GitHub 编号、链接及标签。确认没有重复编号、相互冲突的优先级或状态。只替换失效标签，保留他人的有效分类。公开标签、标题和正文均不得透露漏洞细节，按[安全指南](../SECURITY.md)私密报告。
2. 维护者确认排队后移除 `needs triage`。实际开工时移除过期的排队标签，在关联 PR 中引用原 Issue，由负责人根据实际进度更新记录。验收后按结果处理 Issue，登记或创建 PR 本身不足以证明完成。
3. 优先复用现有标签。确有可复用的新分类时，模块用蓝色（`#2463B5`）和 `area:` 前缀，功能用绿色（`#087F72`）和 `topic:` 前缀，冒号后留一个空格，名称用简短英文，说明中英双语。同步更新本表及相关表单选项，核对仓库中标签拼写。不要按单条 Issue、个人或版本造同义标签。

常用筛选 / Filters · [待分诊 / Needs triage](https://github.com/CZL-Homelab/FaderWeave/issues?q=is%3Aissue+is%3Aopen+label%3A%22needs+triage%22) · [已排队 / Queued](https://github.com/CZL-Homelab/FaderWeave/issues?q=is%3Aissue+is%3Aopen+label%3A%22status%3A+queued%22) · [画布连线 / Canvas wiring](https://github.com/CZL-Homelab/FaderWeave/issues?q=is%3Aissue+is%3Aopen+label%3A%22area%3A+canvas%22+label%3A%22topic%3A+wiring%22)

## English quick reference

Use the title prefix `[FW-YYMM-NNNN]` (registration month in UTC+8, four-digit sequence reset to 0001 every month). Never reuse an assigned ID, even after closure; it is independent of the GitHub issue number. Check open and closed Issues before allocation and after submission; coordinate one allocator when contributors work across machines. Reuse an existing issue for the same feedback, retain its original contents if adding a missing prefix, and keep human-readable, redacted acceptance criteria. Registration alone does not authorize or imply implementation.

Apply the same rules to forms, CLI, API and agent submissions. Forms seed the initial type, `priority: untriaged` and `needs triage`. Maintainers check those defaults and apply the dropdown selections manually after reading the report.

- Choose a primary type (`bug`, `enhancement`, `documentation`, `compatibility` or public `security` maintenance), at least one relevant area and any matching topics from the table above. Ask for missing context. Keep speculative work out of scope. Report vulnerabilities [privately](../SECURITY.md).
- Add `experiment`, `performance` or `accessibility` when directly relevant. Preserve valid existing labels. Reuse labels first. For a reusable new area or topic, follow the prefix and color of its group, add a bilingual description and update the guide and applicable forms.
- Verify the title, ID, URL, issue number, one priority and one intake state. Replace the priority with `priority: high` only on explicit confirmation. Replace `needs triage` with `status: queued` when scheduled. Both decisions are independent. Remove stale intake labels when work starts, link the issue from the PR and record the actual outcome after verification.
