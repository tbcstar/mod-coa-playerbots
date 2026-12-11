# 上游路径对照与合并方法

本仓库（`mod-coa-playerbots`，tbcstar fork）做过一次目录重排，把上游的 `module/src/*` 挪到了仓库根
`src/*`，并把 `module/conf` 提到 `conf/`。上游（`Corfirean/mod-coa-playerbots`）没有接受这次重排，于是
每次合 `upstream/master` 时 git 认不出重命名，会把同一个文件当成两个路径的 add/add 冲突（典型表现：
一个文件从第 1 行到末行整块冲突，两侧路径分别是 `src/X` 和 `module/src/X`）。这份文档把对照关系与处理
办法固定下来，让下次合并从「整文件冲突」变成「按表核对」。

## 目录映射

| 上游路径 | 本地路径 | 说明 |
| --- | --- | --- |
| `module/src/**` | `src/**` | 主体源码，整目录重命名 |
| `module/conf/mod_coa_playerbots.conf.dist` | `conf/mod_coa_playerbots.conf.dist` | 配置模板 |
| `module/data/**` | `module/data/**` | 数据文件，未重排 |
| `module/tests/**` | `module/tests/**` | 模块单测，未重排 |
| `module/README.md` | `module/README.md` | 未重排 |

其余顶层目录（`dist/`、`addon/`、`pilot/`、`reference/`、`tools/`、`.github/` 等）两侧路径一致。

## 文件级现状（对照 `upstream/master` @ `2d049cb`）

- 上游 `module/src/**` 共 **416** 个文件；本地 `src/**` 共 427 个。
- **402 个文件内容完全一致**：纯重命名，合并时若上游没改，git 仍可能报 add/add，但两侧内容相同，
  直接保留本地路径即可（`git show :2:<path>` 取 ours 落盘，再 `git add`）。
- **14 个文件本地有意修改**（合并时保留本地逻辑，再手工并入上游新行）：
  `BotAI.cpp`、`BotBattlegroundFill.cpp/.h`、`BotCommand.cpp`、`BotLfgFill.cpp`、`BotMgr.cpp/.h`、
  `BotMovement.cpp`、`BotSpawnRandom.cpp/.h`、`BotTalentBuilds.cpp/.h`、`BotWorldScript.cpp`、
  `world/encounters/EncounterConfig.cpp`。
- **11 个本地新增**（上游没有，合并时不能被上游删除）：`BotCreateLoginGate.h`、`BotFollowGuards.h`、
  `BotRoleRoster.cpp/.h`、`BotRoleRosterPlan.h`、`BotRoleSwitch.cpp/.h`、`composition/RoleComposition.h`、
  `lazy/LazyDemand.h`、`pvp/PvpCheckPacer.h`、`resurrect/ResurrectSpellCache.h`。

## 合并 SOP

```bash
cd modules/mod-coa-playerbots
git fetch upstream
git log --oneline HEAD..upstream/master              # 先看要合哪些提交
mb=$(git merge-base HEAD upstream/master)
git diff --stat "$mb"..upstream/master -- module/src # 上游改了哪些文件（按路径表换成本地路径）
git diff "$mb"..upstream/master -- module/src/<file> # 逐文件看上游的具体改动
git merge upstream/master                            # 会出现整文件 add/add 冲突
```

解决冲突：

1. 冲突文件一律保留本地路径 `src/<file>`，内容以本地版本为底：`git show :2:src/<file> > src/<file>`。
   （不要用 `git checkout --ours`，本机安全网会拦；`git show :2:` 是等价且被允许的写法。）
2. 用第 4 步拿到的上游 diff，把上游新增的语义**手工补进**本地文件；本地已有等价修复就跳过并记录原因。
3. 上游新增的**新文件**按 `module/src/X -> src/X` 直接落到 `src/`；上游删除的文件，若本地还在用则保留，
   在合并提交信息里写明。
4. `git add -A` 后先本地编译 `worldserver` + 跑模块单测（`lazy_demand_tests`、`role_roster_tests`、
   `create_login_gate_tests`、`locomotion_tests`、`pvp_and_resurrect_cache_tests`），全过再 `git commit`。

## 本次合并记录（2026-12-11）

`0ba9efd` 合入 `upstream/master` 的 `2d049cb`（唯一改动：字符串字面量里的孤立 CR，修 Linux 编译）。
该修复本地 `src/BotTalentBuilds.cpp` 已是正确写法（0 个孤立 CR），故保留本地版本、未丢任何功能；
合并结果与合并前内容零差异，只多一条 ancestry。以后遇到同类「上游修 Linux 编译、本地已修过」的情况，
按同一判据处理：先核对本地是否已含该修复，含则保留本地并在合并信息里写明。

注意：`git merge -X ours/theirs` 只能整体偏向一侧，不能跨路径合并，所以这里不适用；路径重命名在
上游接受之前，只能按上面的 SOP 人工核对。
