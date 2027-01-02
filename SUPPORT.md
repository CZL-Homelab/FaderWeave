# Get help · 获取帮助

| I want to… | Go to |
| --- | --- |
| Run my first mix · 体验演示 | [Quick start](README.md#quick-start) · [中文指南](README.zh-CN.md) |
| Set up audio on Windows · 桌面混音 | [Studio setup](docs/desktop.md) · [中文接线指南](docs/desktop-quickstart.txt) |
| Ask a question · 使用问题 | [Q&A](https://github.com/CZL-Homelab/FaderWeave/discussions/categories/q-a) |
| Discuss an idea · 讨论想法 | [Ideas](https://github.com/CZL-Homelab/FaderWeave/discussions/categories/ideas) |
| File a reproducible bug or a compatibility report · 报告问题 | [Issue forms](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose) |
| Check IDs and labels · 了解编号和分类 | [Issue registration guide · 登记规范](docs/feedback-register.md) |
| Report a vulnerability · 私密报告安全问题 | [Private advisory](https://github.com/CZL-Homelab/FaderWeave/security/advisories/new) |

## First checks

**The meters move but I hear nothing.** The standalone HTML simulates a session. Studio's Silent test runs in memory. To mix audio, use [Studio with assigned endpoints](docs/desktop.md#connect-real-devices). For a separate Hydra Mixer instance, follow [observer setup](README.md#observe-a-local-hydra-mix) and make edits in Hydra.

**Hydra will not connect.** Confirm the local dashboard is running and the port matches. Keep LAN Remote off. A rejected code or a changed code stops retries. Restart the FaderWeave console and enter the current code in the terminal. Use the complete link from that run, then stop the terminal with **Ctrl+C** when finished.

**A path changed after recall.** Check the matrix and source descriptions. In Studio, reselect and reconnect application inputs. In Hydra, a scene can restore a send by slot while a different source occupies that slot. See [the example](docs/architecture.md#slot-identity-and-scene-changes).

**MCP reports no live snapshot.** Confirm the running terminal was started with `--hydra --allow-mcp`, both processes use the same checkout and the observer is connected. Follow [access and recovery](docs/mcp.md#access-and-recovery).

Public posts are searchable. Use slot IDs and generic names. 请勿在公开讨论中粘贴访问码、本机链接、真实设备名、会话文件或录音。
