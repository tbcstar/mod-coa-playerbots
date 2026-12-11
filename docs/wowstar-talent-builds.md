# Wowstar 天赋构建参考数据

模块的天赋方案默认来自 `reference/wowstar-talent-builds.json`。这是一份**网页数据的留档副本**，
不是手写数据：脚本从站点资产抓取后原样保留已发布字段（含 `alloc`），只额外生成加载器读取的
`picks` 列表。

## 数据来源

- 站点：`https://wowstar.online/talent/`（页面自述数据来自 `kami-labs.fr/ascension/builds`，共 70 条构建）
- 资产：`https://wowstar.online/talent/data/builds.js?v=<yyyymmdd>`
- 每条构建自带 `source` 字段，指向 kami-labs 的构建页面（例如
  `https://kami-labs.fr/ascension/build-primaliste-veilleur-du-bosquet-coa/`）。

## 更新步骤

1. 抓取资产（保留 `?v=` 版本号，它就是页面引用的站点版本）：

   ```
   https://wowstar.online/talent/data/builds.js?v=20261207
   ```

2. 转换并留档来源信息：

   ```
   py -3.12 tools/import_wowstar_builds.py \
     --input wowstar-builds-<date>.js \
     --output reference/wowstar-talent-builds.json \
     --source-url "https://wowstar.online/talent/data/builds.js?v=20261207" \
     --site-version 20261207 --fetched-at 2026-12-11
   ```

   脚本会校验：70 条构建、id 唯一、每个 `classSlug:specId` 唯一、`points == Σrank`、
   `source` 必须是 kami-labs 页面；任何一条不符就整体失败，不会产出半份数据。

3. 抽查（每次更新至少 3 条，按 `source` URL 对照页面）：确认 `alloc` 与网页一致、点数一致，
   并记录在提交说明里。

4. 启动日志会打印一行来源（`Reference: url=… siteVersion=… fetchedAt=… sha256=…`）以及
   `coverage X/Y class:spec combos`；游戏内 `.botcmd talenttest <bot>` 第一行显示该 bot 方案
   来自哪个构建与哪个参考版本。

## 加载顺序

1. `CoaBots.TalentBuildsPath` 指向的文件（若存在）；
2. `reference/wowstar-talent-builds.json`（当前维护版本）；
3. `reference/ascensionsidekick-level-builds.json`（旧版兜底，格式不同但加载器仍支持）。

`picks` 里的行等级来自客户端 Talent.dbc 的 `RequiredLevel`（`CoATalentEntry`），按等级排序后
由 `ApplyBuildForLevel` 逐级应用；低于 10 级不应用。

## 回退

删除或改名 `reference/wowstar-talent-builds.json` 即可回到 ascensionsidekick 数据；两者互不影响。
若想临时用别的文件，把 `CoaBots.TalentBuildsPath` 指向它，重启 worldserver。
