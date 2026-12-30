# Contributing to FaderWeave

Thanks for helping improve the mixer and graph. English and Chinese are welcome. 欢迎用中文描述使用场景、复现步骤、测试结果和改进建议。

Read the [code of conduct](CODE_OF_CONDUCT.md). Use [Discussions](https://github.com/CZL-Homelab/FaderWeave/discussions) for questions and open-ended designs. For a reproducible defect, concrete feature request or hardware result, [choose an issue form](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose). Report vulnerabilities through [the private channel](SECURITY.md).

## Run a checkout

Fork the project on GitHub and clone your fork. Use Node 24 and a current Chrome or Edge. The application has no npm runtime dependencies.

```sh
git switch -c fix/short-description
node start.mjs
```

Open the local link printed by the terminal. The demo needs no audio hardware. Try **Share music**, mute the microphone and compare V1 in the mixer, routing graph and matrix. Use **Ctrl+C** to stop the service.

For [Windows Studio](docs/desktop.md), run `.\scripts\build-desktop.ps1 -SelfTest` on Windows. Use **Silent test** to try the native mixer without opening devices. Test real endpoints only with explicit permission in a disposable setup.

## Develop in parallel on Windows and Fedora

Keep `main` as the tested integration point. Start each independent change from the current remote base in a separate branch and worktree. For example, one contributor can work on the graph while another verifies the Linux host. These commands assume the shared repository is `origin`. For a fork, fetch and branch from `upstream/main`, then push your topic to your fork.

```sh
git fetch origin main
git worktree add --no-track -b feat/graph-guides ../fw-guides origin/main
cd ../fw-guides
git rev-parse HEAD
```

- Before editing, agree on a branch owner, touched files, interface, base SHA and verification steps. Give shared schemas, translations, asset lists and build files one integrator. Keep each worktree's dependencies and build outputs local.
- Push with `git push -u origin feat/graph-guides` after committing. Open one PR per independently testable change. Link dependencies. For a dependent change, base its draft PR on the prerequisite branch. After a squash merge, replay only the dependent commits onto the new main in a fresh topic branch and rerun the combined checks.
- For a handoff, push a reviewed checkpoint, record the exact commit, PR, pending work and tests passed or skipped. The next machine fetches that branch, checks the SHA and takes over only after the previous writer stops. For simultaneous changes use different branches. Never force-push another contributor's work.
- Review the final diff and CI on the current base. Merge through a PR, then run `git pull --ff-only origin main` in a clean main checkout. If it diverged, preserve the local work and inspect the history. Installation and release are separate decisions.

### Windows 与 Fedora 协作

从最新主线为每条独立任务建立分支和工作树，命令见上。只需接手已有分支时，在另一台机器的干净仓库执行以下命令，分支名换成实际交接分支。

```sh
git fetch origin
git worktree add --track -b feat/graph-guides ../fw-guides origin/feat/graph-guides
git -C ../fw-guides rev-parse HEAD
```

1. 开工前约定负责人、基线提交、文件范围、接口和验收方法。共享协议、翻译、资源清单及构建文件由一人整合。两台机器同时开发时各用独立分支，依赖目录、构建产物和本机配置留在各自工作树。
2. 每项独立改动单开 PR。有关联的 PR 互相链接，依赖其他分支时先以它为目标开草稿。上游压缩合并后从新主线开分支，只移植下游独有的提交，再做组合回归。
3. 换机前先提交并推送已检查的进度，在 PR 里写清分支、提交 SHA、已测与未测项、下一步和回退方法。接手人按上面的命令核对 SHA，原负责人停写后再接手同一分支。不要强推覆盖他人提交。
4. 在 Windows 用合成设备，在 Fedora 用[隔离的 PipeWire 测试环境](docs/verification.md#linux-checks)。核对最新基线下的差异和 CI 后通过 PR 合并。干净的主线只做快进同步，出现分叉时先保留本地工作再排查。合并、更新本机和发布版本分别处理。

## Make one verifiable change

- Follow the [engineering principles](docs/principles.md) · [开发宗旨](docs/principles.zh-CN.md). Describe the user benefit and how to undo the change. When runtime cost changes, compare the affected states with a baseline, including the feature switched off. Explain resource limits, cleanup, failure behavior and any gaps in measurement.
- For signal behavior, add a synthetic case to [tests](tests/) and put the shared rule in [packages/routes](packages/routes/). Preserve source tracking and clear stale data after a disconnect.
- For UI work, update [both languages](apps/console/i18n.mjs), check narrow and desktop widths, keyboard use and reduced motion. Generate public screenshots from the demo only.
- Keep Hydra access read-only and bound to loopback. Keep Studio's device selection and start review explicit. Do not add arbitrary host selection, permanent tokens, telemetry or recorded user sessions.
- Include version and platform information when reporting compatibility. Replace private names with generic slot labels. Omit recordings, profile exports, real launch URLs, access codes and raw frames.

## Test and submit

```sh
npm run check
npm ci --ignore-scripts
npm run test:browser
npm run test:studio
```

The first command runs source checks and Node tests. The other commands prepare and run headless browser tests. See [verification](docs/verification.md) for Edge, synthetic previews, optional native tests and hardware coverage. Consult [AGENTS.md](AGENTS.md) for the code map.

Stage the intended files and review them before committing.

```sh
git diff --cached --stat
git diff --cached --check
node scripts/check.mjs --staged
```

Open a pull request against `main`. Explain what changed, how to reproduce it, tests run and any remaining gaps. Link a relevant issue if one exists. External workflow runs need maintainer approval. Keep the branch up to date, resolve review threads and wait for the required checks. Maintainers can squash or rebase the change.

## Preserve attribution

New original contributions use [AGPL-3.0-only](LICENSE). The three adapted files under [third_party/audiorouter](third_party/audiorouter/) retain [GPL-3.0-only](LICENSES/GPL-3.0-only.txt). Preserve notices and record modification dates. For new third-party material, provide the source path, exact revision, authors, terms and changes in [the notices](THIRD_PARTY_NOTICES.md) and update [the manifest](third_party/upstreams.json). Include only material you have the right to contribute.
