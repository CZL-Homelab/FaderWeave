# Contributing to FaderWeave

Thanks for helping improve the mixer and graph. English and Chinese are welcome. 欢迎用中文描述使用场景、复现步骤、测试结果和改进建议。

Read the [code of conduct](CODE_OF_CONDUCT.md). Use [Discussions](https://github.com/CZL-Homelab/FaderWeave/discussions) for questions and open-ended designs. For a reproducible defect, concrete feature request or hardware result, [choose an issue form](https://github.com/CZL-Homelab/FaderWeave/issues/new/choose). Report vulnerabilities through [the private channel](SECURITY.md).

## Register an issue / 登记反馈

Search open and closed issues first. Use a plain title and the closest form. Maintainers follow the [registration and label guide](docs/feedback-register.md) to assign the ID, verify the type, select areas and applicable topics, and confirm one priority and one intake state. Link the original issue in any related PR.

先查已开和已关的 Issue。提交者选最接近的表单，写明场景和验收条件。登记负责人按 [Issue 登记与标签规范](docs/feedback-register.md) 统一编号，核对类型、模块、功能、优先级和状态。通过 CLI、API 或代理登记也要回读核对。关联 PR 请引用原 Issue，方便跟踪验收。

## Run a checkout

Fork the project on GitHub and clone your fork. Set the shared repository as `upstream` with `git remote add upstream https://github.com/CZL-Homelab/FaderWeave.git`. Use Node 24 and a current Chrome or Edge. The application has no npm runtime dependencies.

```sh
git fetch upstream develop
git switch --no-track -c fix/short-description upstream/develop
node start.mjs
```

Open the local link printed by the terminal. The demo needs no audio hardware. Try **Share music**, mute the microphone and compare V1 in the mixer, routing graph and matrix. Use **Ctrl+C** to stop the service.

For [Windows Studio](docs/desktop.md), run `.\scripts\build-desktop.ps1 -SelfTest` on Windows. Use **Silent test** to try the native mixer without opening devices. Test real endpoints only with explicit permission in a disposable setup.

## Develop in parallel on Windows and Fedora

Keep two protected branches. `main` is the default and holds accepted changes. `develop` integrates work from both platforms. Use `feat/*`, `fix/*`, `perf/*`, `refactor/*` or `chore/*` for short tasks. GitHub deletes merged topic branches automatically.

1. Target **develop** explicitly in every topic PR. Squash independent tasks. For a branch carrying a main sync, use a merge commit to preserve ancestry.
2. After integration testing, open a PR from this repository's **develop** into **main**. Record the tested SHA, Windows and Fedora results, gaps and rollback. Pause merges into develop during final review. If its tip moves, repeat acceptance.
3. Use a merge commit for promotion. Before the next promotion, if develop lacks the latest main merge commit, bring it in via a sync PR into develop using a merge commit. A topic based on develop that merges origin/main can carry that sync. Never reset a shared branch. Check both histories with `git merge-base --is-ancestor origin/main origin/develop` before promotion.

Start each independent change from the current remote base in a separate branch and worktree. For example, one contributor can work on the graph while another verifies the Linux host. Run these commands from the primary checkout. On Windows keep linked worktrees together in its ignored `.worktrees/` directory. Check `git worktree list` first and reuse an existing checkout for the same branch. These commands assume the shared repository is `origin`. For a fork, fetch and branch from `upstream/develop`, then push your topic to your fork.

```sh
git fetch origin --prune
git worktree add --no-track -b feat/graph-guides .worktrees/fw-guides origin/develop
cd .worktrees/fw-guides
git rev-parse HEAD
```

- Before editing, agree on a branch owner, touched files, interface, base SHA and verification steps. Give shared schemas, translations, asset lists and build files one integrator. Keep each worktree's dependencies and build outputs local.
- Push the first verified checkpoint with `git push -u origin feat/graph-guides`. Push each subsequent verified checkpoint to the same topic so other contributors can see the work before handoff. Open one PR per independently testable change. Link dependencies. For a dependent change, wait for its prerequisite to reach develop, then replay only your own commits on the updated base and rerun combined checks.
- For a handoff, push a reviewed checkpoint, record the exact commit, PR, pending work and tests passed or skipped. The next machine fetches that branch, checks the SHA and takes over only after the previous writer stops. For simultaneous changes use different branches. Never force-push another contributor's work.
- Review the final diff and CI on the current base. After each merge run `git pull --ff-only` in the clean checkout tracking the target branch. If it diverged, preserve the local work and inspect the history. Installation and release are separate decisions.

### Windows 与 Fedora 协作

长期保留 `main` 和 `develop`。默认分支 `main` 只接收本仓库 `develop` 的验收 PR。Windows 和 Fedora 从最新 `origin/develop` 各开临时分支，建 PR 时手动选择 **base 为 develop**。临时分支合并后自动删除。两个长期分支禁止强推、直接推送和删除。

下面以两台机器各自克隆共享仓库为例。在主仓库根目录执行命令。Windows 工作树统一放进该仓库已忽略的 `.worktrees/` 目录。先用 `git worktree list` 核对已有分支和路径，已签出的分支直接进入对应目录快进更新。

```sh
git fetch origin --prune
git worktree add --track -b develop .worktrees/fw-develop origin/develop
git -C .worktrees/fw-develop pull --ff-only
# Windows
git worktree add --no-track -b feat/graph-guides .worktrees/fw-guides origin/develop
# Fedora
git worktree add --no-track -b fix/linux-host ../fw-linux origin/develop
```

只需接手已有分支时，在另一台机器的干净仓库执行以下命令，分支名换成实际交接分支。

```sh
git fetch origin
git worktree add --track -b feat/graph-guides .worktrees/fw-guides origin/feat/graph-guides
git -C .worktrees/fw-guides rev-parse HEAD
```

1. 开工前约定负责人、基线提交、文件范围、接口和验收方法。共享协议、翻译、资源清单及构建文件由一人整合。两台机器同时开发时各用独立分支，依赖目录、构建产物和本机配置留在各自工作树。
2. 每完成一个可复验的阶段就推送自己的临时分支，让另一端及时看到进度。首次执行 `git push -u origin feat/graph-guides`，后续在同一分支执行 `git push`。每项独立改动单开 PR。有关联的 PR 互相链接，有依赖时等前置 PR 合入 develop，再从最新 develop 开分支，只移植下游独有的提交，再做组合回归。
3. 换机前先提交并推送已检查的进度，在 PR 里写清分支、提交 SHA、已测与未测项、下一步和回退方法。接手人按上面的命令核对 SHA，原负责人停写后再接手同一分支。不要强推覆盖他人提交。
4. 在 Windows 用合成设备，在 Fedora 用[隔离的 PipeWire 测试环境](docs/verification.md#linux-checks)。核对最新基线下的差异和 CI 后通过 PR 合并。两个长期分支分别在干净工作树执行 `git pull --ff-only` 快进同步，出现分叉时先保留本地工作再排查。合并、更新本机和发布版本分别处理。
5. 独立任务优先压缩合并。验收前用 `git fetch origin` 和 `git merge-base --is-ancestor origin/main origin/develop` 检查基线。若缺上次主线合并提交，在基于 develop 的临时分支执行 `git merge origin/main`，通过 PR 用 **Create a merge commit** 合入 develop，保留主线历史。不要压缩这次同步。
6. 组合验收后提交 `develop → main` PR，写清验收提交、两端结果、未测项和回退方法。审核期间暂停向 develop 合并，有新提交就重新验收。待必需检查通过、讨论解决后使用合并提交。合并后两条分支的 SHA 可以不同，用 `git diff --exit-code origin/main origin/develop` 核对内容。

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

Open a topic pull request against `develop`. Explain what changed, how to reproduce it, tests run and any remaining gaps. Link a relevant issue if one exists. External workflow runs need maintainer approval. Keep the branch up to date, resolve review threads and wait for the required checks. Reserve `main` for a tested promotion from `develop`.

## Preserve attribution

New original contributions use [AGPL-3.0-only](LICENSE). The three adapted files under [third_party/audiorouter](third_party/audiorouter/) retain [GPL-3.0-only](LICENSES/GPL-3.0-only.txt). Preserve notices and record modification dates. For new third-party material, provide the source path, exact revision, authors, terms and changes in [the notices](THIRD_PARTY_NOTICES.md) and update [the manifest](third_party/upstreams.json). Include only material you have the right to contribute.
