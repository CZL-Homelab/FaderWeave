# Feedback register / 反馈编号规范

GitHub Issues is the authority for feedback registration. A feedback ID is not the GitHub issue number, a release version, a branch name or a claim that the request has been implemented.

## 编号与标题

- 格式：`FW-YYMM-NNNN`，标题统一为 `[FW-YYMM-NNNN] 原标题`。例如 2027 年 1 月第一条为 `[FW-2701-0001] 示例反馈`。
- `YYMM` 为登记月份的两位年、两位月（团队统一按北京时间 UTC+8）；`NNNN` 为当月四位顺序号，从 `0001` 开始。新月重置为 `0001`；旧 Issue 不随月份变号。达到 `9999` 时暂停领号，由维护者统一调整规则。
- 编号属于反馈记录，不等于 GitHub 的 `#119` 等平台编号。用 Issue URL 或 GitHub # 进行原生引用，两种编号均可用于查找；登记号不可复用，包括已关闭、重复或撤回的 Issue。
- 既有未编号的 Issue 由维护者统一补号，只在标题前加入编号，保留原题、正文、评论、状态及原链接。使用原 Issue 而非为同一反馈重新开一条。

## 跨机器、多人领号

1. 先在 [GitHub Issues](https://github.com/CZL-Homelab/FaderWeave/issues) 检查同问题是否已登记，同时检索**已开和已关**的当月编号；检查标题和正文，不能只看当前本地工作树或未关闭列表。
2. 由当次登记负责人根据远端已使用的最大顺序号分配下一个编号。不可跳过并发核对：多个机器或成员同时登记时协调单一领号人、逐条登记。如果预分配编号已经占用，停止并重新核对；不能覆盖他人 Issue。
3. 使用现有 [Issue forms](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose)，提交后立刻回读编号、标题、GitHub # 和链接，重新检查是否发生碰撞；若出现冲突由登记负责人协调保留原记录、更正新记录并说明，避免自动批量改名。
4. 正文区分需求、复现缺陷、实验与验收结果；登记不表示批准或完成开发。列出可验证条件、仍待验证项、版本和通用平台信息；不上传个人设备名、私有配置、访问凭据、会话原文、原始截图或音频。安全漏洞使用 [私密报告渠道](../SECURITY.md)。

## 标签分诊与分类

每条已编号反馈至少有以下四个维度。优先复用仓库 [现有标签](https://github.com/CZL-Homelab/FaderWeave/labels)，不要为每项功能再造同义标签。

| 维度 | 采用的标签及规则 |
| --- | --- |
| 类型 | `bug`（已确认或有具体复现的缺陷）、`enhancement`（功能建议或实验性改进）、`documentation`（文档）、`security`（只限可公开的通用安全加固维护）；按实际反馈选用，需求未证实不标为 bug。 |
| 领域 | 根据实际影响选择既有 `UI`、`area: mixer`、`area: routing`、`area: hydra`、`area: mcp`、`ci` 等；确有跨领域影响可加多个，不重复增加含义近似的标签。 |
| 优先级 | `priority: untriaged` 表示尚未确定优先级；明确高优先事项用 `priority: high`。同一条反馈只保留一个适用优先级，未决定不能猜测 P0/P1 或日期；高优先级不等同指定工期。 |
| 状态 | `needs triage` 表示仍待维护者分诊或复现；`status: queued` 表示已登记并纳入后续安排，尚未开始实施。按实际状态选一，不同时标两个。开始/完成后由负责人结合实际 PR、Issue 状态更新；不可在仅登记时标进行中或完成。 |

登记后回读编号、标题和标签是否齐全。待分诊的反馈保留 `priority: untriaged`；确认优先级后替换该标签，不叠加冲突优先级。已有同事反馈补号时保留其有效原有标签，只增加缺失维度，不为了统一外观删除其他有意义的兼容性、无障碍或协作标签。安全问题只在公开 Issue 描述不敏感的维护目标，具体漏洞证据遵循 [Security 指南](../SECURITY.md)，不能靠标签或正文公开敏感信息。

示例：预设/工作流采用 `enhancement` + `UI`，节点连线采用 `enhancement` + `area: routing`，静态扫描整改采用 `security` + `ci`（只登记公开加固维护）。继续补齐各自允许的优先级和状态。

## English quick reference

Use the title prefix `[FW-YYMM-NNNN]` (registration month in UTC+8, four-digit sequence reset to 0001 every month). Never reuse an assigned ID, even after closure; it is independent of the GitHub issue number. Check open and closed Issues before allocation and after submission; coordinate one allocator when contributors work across machines. Reuse an existing issue for the same feedback, retain its original contents if adding a missing prefix, and keep human-readable, redacted acceptance criteria. Registration alone does not authorize or imply implementation.

Label each numbered issue with a type, a relevant area, one priority and one current triage/queue state. Reuse existing labels; use `priority: untriaged` when no priority is decided, `priority: high` only when explicitly established, `needs triage` for reports needing classification, and `status: queued` for registered work that has not started. Do not label a request as in progress or complete merely because it was registered.
