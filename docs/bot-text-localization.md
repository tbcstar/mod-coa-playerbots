# Bot text localization (Chinese)

All player-visible text produced by mod-coa-playerbots is sent through the single
translation table in `src/BotStrings.h` / `src/BotStrings.cpp`: source code keeps the
English literal and wraps it with `BotStrings::Tr(...)`, which returns the Chinese text
from the table (or the input unchanged when a literal is not listed). Add or edit a
translation by editing the matching entry in `src/BotStrings.cpp`.

Other player-facing paths:

- Bot dialogue / chatter / roleplay / world-brain talk is table-driven in `DialoguePool.cpp`
  plus `module/data/dialogue/*.json`; those already ship zhCN lines and are resolved by
  `DialogueLocalization::ResolveText` (requested locale, then server default, then enUS).
  `BotDialogueManager::Emit` now picks the locale of the listener, the speaker, or any
  human member of the speaker's party, so bots speak Chinese to Chinese clients even when
  the bot account itself is enUS.
- Encounter narration lines in `src/world/encounters/EncounterNarrator.cpp` are Chinese
  literals in source (they are looked up directly, not through BotStrings).
- Machine/protocol output stays English on purpose: addon wire messages (`COABOT`, `GETBOTS`,
  `BOTPAGE`, `SPEC:`, `ROLES:`, ...), `BOTPAGE`/`GetBotList` lines, `STOCK:` lines
  (`GetStockLines`), `CoaBotPerf::Status()` metrics, the `DSTAT ` training dump, file paths
  and exception text (`e.what()`), and server log output. English source literals remain in
  `BotStrings.cpp` as lookup keys and in `BotEconomy::GetStockLines`.

Total wrapped player-facing literals with a Chinese translation: **368** (in 10 files).

| File | Line | English source | Chinese output |
|---|---:|---|---|
| `BotAI.cpp` | 7231 | `Bot profile for '{}': {} (seed {}).` | `机器人档案 '{}'：{}（种子 {}）。` |
| `BotAI.cpp` | 7232 | `  quest {}, gather {}, fish {}, grind {}, patience {}, social {}.` | `  任务 {}，采集 {}，钓鱼 {}，刷怪 {}，耐心 {}，社交 {}。` |
| `BotAI.cpp` | 7234 | `  current solo intent: {} ({} sec remaining).` | `  当前单人意图：{}（剩余 {} 秒）。` |
| `BotAI.cpp` | 7260 | `Abilities of '{}': class {}, level {}, spec {}, role {}, shapeshift form {}.` | `机器人 '{}' 的技能：职业 {}，等级 {}，专精 {}，定位 {}，变形形态 {}。` |
| `BotAI.cpp` | 7262 | `  ruleset: server={} bot={} (RealmID={}, CoA.ClassModel='{}', GameModes.Realm='{}').` | `  规则集：服务器={} 机器人={}（RealmID={}，CoA.ClassModel='{}'，GameModes.Realm='{}'）。` |
| `BotAI.cpp` | 7268 | `  WARNING: spec is 0 -- no combat profile can match, the bot falls back to the legacy rotation.` | `  警告：专精为 0，没有可匹配的战斗配置，机器人将回退到旧版循环。` |
| `BotAI.cpp` | 7284 | `  NO combat profile for this class/spec/role: the bot uses the generic legacy rotation.` | `  该职业/专精/定位没有战斗配置：机器人使用通用旧版循环。` |
| `BotAI.cpp` | 7291 | `  profile '{}': {} abilities (spec {}).` | `  配置 '{}'：{} 个技能（专精 {}）。` |
| `BotAI.cpp` | 7299 | `  [NOT KNOWN] {} root {}: HasSpell(root)={} HasSpell(twin {})={} SpellInfo(root)={} SpellInfo(twin)={}` | `  [未知] {} 根技能 {}：HasSpell(根)={} HasSpell(双子 {})={} SpellInfo(根)={} SpellInfo(双子)={}` |
| `BotAI.cpp` | 7326 | `  [ok] {} root {} -> {}{}{}` | `  [正常] {} 根技能 {} -> {}{}{}` |
| `BotAI.cpp` | 7329 | `  => {}/{} profile abilities resolved ({} via Reborn twin, {} blocked by current form).` | `  => 已解析 {}/{} 个配置技能（{} 个通过 Reborn 双子，{} 个被当前形态阻挡）。` |
| `BotAI.cpp` | 7332 | `  => the bot knows NONE of the profile's abilities: it cannot use any of them.` | `  => 机器人不认识该配置的任何技能，一个都用不了。` |
| `BotAI.cpp` | 7353 | `  spellbook: {} active spells, {} usable (non-passive), {} with id >= {}.` | `  法术书：{} 个已激活法术，{} 个可用（非被动），{} 个 id >= {}。` |
| `BotAI.cpp` | 7360 | `  talent ranks picked: {} (free-pick build); pet: {}.` | `  已选天赋点数：{}（自由选取构筑）；宠物：{}。` |
| `BotAI.cpp` | 7388 | `  gear: {}/17 slots filled, average item level {}{}.` | `  装备：已装备 {}/17 个槽位，平均物品等级 {}{}。` |
| `BotAI.cpp` | 7409 | `Resource snapshot for '{}' (class {}):` | `机器人 '{}' 的资源快照（职业 {}）：` |
| `BotAI.cpp` | 7416 | `  {}: {} (max unknown)` | `  {}：{}（上限未知）` |
| `BotAI.cpp` | 7419 | `  (no resource channels found -- this should never happen, native power is always present)` | `  （没有找到资源通道，这不应该发生，原生能量总是存在的）` |
| `BotAI.cpp` | 7427 | `Resource requirements for '{}', spell {}:` | `机器人 '{}' 的技能 {} 的资源需求：` |
| `BotAI.cpp` | 7435 | `  (no requirements -- either a free ability or an unknown spell id)` | `  （无需求，可能是免费技能或未知法术 id）` |
| `BotAI.cpp` | 7448 | `  {} {}: not currently active (condition: {}).` | `  {} {}：当前未激活（条件：{}）。` |
| `BotAI.cpp` | 7472 | `  {} {}: need {}, have {} ({}). {}` | `  {} {}：需要 {}，当前 {}（{}）。{}` |
| `BotAI.cpp` | 7478 | `CanAfford: {}` | `是否负担得起：{}` |
| `BotAI.cpp` | 7500 | `Strategy status for '{}' (class {}, spec {}, role {}):` | `机器人 '{}' 的策略状态（职业 {}，专精 {}，定位 {}）：` |
| `BotAI.cpp` | 7501 | `  Strategy: {}` | `  策略：{}` |
| `BotAI.cpp` | 7514 | `  Phase: {} (OpenerCompleted: {})` | `  阶段：{}（起手已完成：{}）` |
| `BotAI.cpp` | 7518 | `  Baseline Form Aura: {} (Active: {})` | `  基础形态光环：{}（激活：{}）` |
| `BotAI.cpp` | 7530 | `  Form State Status: {}` | `  形态状态：{}` |
| `BotAI.cpp` | 7531 | `  Pull Readiness: {} (reason: {})` | `  开怪就绪：{}（原因：{}）` |
| `BotAI.cpp` | 7532 | `  TankReady: {} \| HealerReady: {}` | `  坦克就绪：{} \| 治疗就绪：{}` |
| `BotAI.cpp` | 7536 | `  Resource Policies ({}):` | `  资源策略（{}）：` |
| `BotAI.cpp` | 7556 | `    [{}] id:{} \| minToEngage:{} \| defensiveReserve:{} \| overcapThresh:{} \| reserveForDef:{} \| allowDumpBurst:{}` | `    [{}] id:{} \| 最低开战:{} \| 防御预留:{} \| 溢出阈值:{} \| 防御预留量:{} \| 允许倾泻爆发:{}` |
| `BotAI.cpp` | 7756 | `BotAI: '{}' role signals -- off={} (e.g. {}), taunt={} (e.g. {}), heal={} (e.g. {}), buff={} (e.g. {}), int={} (e.g. {}), aoe={} (e.g. {}), burst={} (e.g. {}), dist={:.1f}yd.` | `BotAI：'{}' 的定位信号——输出={}（如 {}），嘲讽={}（如 {}），治疗={}（如 {}），增益={}（如 {}），打断={}（如 {}），群攻={}（如 {}），爆发={}（如 {}），距离={:.1f}码。` |
| `BotBattlegroundFill.cpp` | 531 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotBattlegroundFill.cpp` | 538 | `BotMgr: invalid battleground type id {}.` | `BotMgr: 无效的战场类型 id {}。` |
| `BotBattlegroundFill.cpp` | 547 | `BotMgr: type id {} is an arena, not a battleground.` | `BotMgr: 类型 id {} 是竞技场，不是战场。` |
| `BotBattlegroundFill.cpp` | 554 | `BotMgr: bot '{}' is already in a battleground.` | `BotMgr: 机器人 '{}' 已在战场中。` |
| `BotBattlegroundFill.cpp` | 566 | `BotMgr: no battleground bracket covers bot '{}' at level {}.` | `BotMgr: 没有适用于 {} 级机器人 '{}' 的战场分组。` |
| `BotBattlegroundFill.cpp` | 574 | `BotMgr: bot '{}' has no free battleground queue slot.` | `BotMgr: 机器人 '{}' 没有空闲的战场排队栏位。` |
| `BotBattlegroundFill.cpp` | 580 | `BotMgr: bot '{}' can't join (deserter debuff?).` | `BotMgr: 机器人 '{}' 无法加入（有逃亡者减益？）。` |
| `BotBattlegroundFill.cpp` | 586 | `BotMgr: bot '{}' isn't eligible for this battleground at its level.` | `BotMgr: 机器人 '{}' 的等级不符合该战场的条件。` |
| `BotBattlegroundFill.cpp` | 613 | `BotMgr: bot '{}' (team {}) joined the queue for battleground type {}.` | `BotMgr: 机器人 '{}'（阵营 {}）已加入类型 {} 的战场队列。` |
| `BotCommand.cpp` | 192 | `BotMgr: companions are raised on demand here; manual spawning is disabled (CoaBots.Lazy.AllowManualSpawn = 0).` | `BotMgr: 这里的队友按需自动加入；手动生成已禁用（CoaBots.Lazy.AllowManualSpawn = 0）。` |
| `BotCommand.cpp` | 223 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 239 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 256 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 270 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 288 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 295 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 308 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 312 | `ROSTER map {} difficulty {}: {}` | `花名册 地图 {} 难度 {}：{}` |
| `BotCommand.cpp` | 317 | `EVENTS: {}` | `事件：{}` |
| `BotCommand.cpp` | 328 | `STATE bosses {}\| data {}` | `状态 首领 {}\| 数据 {}` |
| `BotCommand.cpp` | 351 | `NEAR {}` | `附近 {}` |
| `BotCommand.cpp` | 361 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 370 | `MANASPELLS class {} power {}: {}` | `法力法术 职业 {} 资源 {}：{}` |
| `BotCommand.cpp` | 385 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 392 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 403 | `BotMgr: lfg state before {} after {}; lock status of dungeon {}: {}; queue mode {}; deserter aura {}; in group {}; options {}.` | `BotMgr: 随机本状态 之前 {} 之后 {}；地下城 {} 的锁定状态：{}；排队模式 {}；逃亡者光环 {}；是否在队伍中 {}；选项 {}。` |
| `BotCommand.cpp` | 408 | `BotMgr: bot '{}' asked to join LFG for dungeon {} as role {}.` | `BotMgr: 机器人 '{}' 请求以 {} 定位加入地下城 {} 的随机本队列。` |
| `BotCommand.cpp` | 418 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 433 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 440 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotCommand.cpp` | 453 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 459 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotCommand.cpp` | 481 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 487 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotCommand.cpp` | 497 | `Usage: .botcmd invitebot <player guid> <tank\|healer\|dps>` | `用法：.botcmd invitebot <玩家 guid> <tank\|healer\|dps>` |
| `BotCommand.cpp` | 515 | `Bot revive: usage -- .botcmd revive <charLowGuid>.` | `机器人复活：用法——.botcmd revive <角色低 guid>。` |
| `BotCommand.cpp` | 522 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 528 | `Bot revive: this bot is alive.` | `机器人复活：该机器人还活着。` |
| `BotCommand.cpp` | 533 | `Bot revive: '{}' will release its spirit on the next tick.` | `机器人复活：'{}' 将在下一个 tick 释放灵魂。` |
| `BotCommand.cpp` | 545 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 550 | `Bot gear: this bot is busy; try again when idle.` | `机器人装备：该机器人正忙，请稍后再试。` |
| `BotCommand.cpp` | 570 | `Usage: .botcmd freshen <charLowGuid> [level]` | `用法：.botcmd freshen <角色低 guid> [等级]` |
| `BotCommand.cpp` | 580 | `BotMgr: refusing to freshen '{}' -- class {} is excluded from the companion pool.` | `BotMgr: 拒绝刷新 '{}'——职业 {} 已被排除出队友池。` |
| `BotCommand.cpp` | 588 | `BotMgr: freshened online bot '{}'.` | `BotMgr: 已刷新在线机器人 '{}'。` |
| `BotCommand.cpp` | 610 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 615 | `BotMgr: granted all professions to '{}'.` | `BotMgr: 已为 '{}' 授予全部专业技能。` |
| `BotCommand.cpp` | 623 | `BotMgr: profession-trainer pass done for {} online bot(s).` | `BotMgr: 已完成 {} 个在线机器人的专业技能训练。` |
| `BotCommand.cpp` | 653 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotCommand.cpp` | 660 | `BotMgr: no online guild-mate bots found for '{}'.` | `BotMgr: 找不到 '{}' 的在线同公会机器人。` |
| `BotCommand.cpp` | 662 | `BotMgr: {}` | `BotMgr: {}` |
| `BotCommand.cpp` | 725 | `BotMgr: {} bot(s) logged out; no bot character was deleted.` | `BotMgr: 已登出 {} 个机器人；未删除任何机器人角色。` |
| `BotCommand.cpp` | 735 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotCommand.cpp` | 740 | `BotMgr: queued {} offline bot(s) for login.` | `BotMgr: 已将 {} 个离线机器人加入登录队列。` |
| `BotCommand.cpp` | 748 | `BotMgr: cancelled {} queued bot spawn(s).` | `BotMgr: 已取消 {} 个排队的机器人生成任务。` |
| `BotCommand.cpp` | 825 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 839 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 854 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 864 | `pathtest force={} ok={} type={} points={} length={:.0f} actualEnd=({:.0f}, {:.0f}, {:.0f}) from ({:.0f}, {:.0f}, {:.0f}) to ({:.0f}, {:.0f}, {:.0f})` | `寻路测试 force={} ok={} type={} 点数={} 长度={:.0f} 实际终点=({:.0f}, {:.0f}, {:.0f}) 起点 ({:.0f}, {:.0f}, {:.0f}) 终点 ({:.0f}, {:.0f}, {:.0f})` |
| `BotCommand.cpp` | 878 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 884 | `risk here {:.1f}, at the goal {:.1f} (level {}, team {})` | `此处风险 {:.1f}，目标处 {:.1f}（等级 {}，阵营 {}）` |
| `BotCommand.cpp` | 893 | `risk along the straight line, every tenth:{}` | `沿直线每十个点的风险：{}` |
| `BotCommand.cpp` | 894 | `route: {} waypoint(s)` | `路线：{} 个路径点` |
| `BotCommand.cpp` | 896 | `  ({:.0f}, {:.0f}) risk {:.1f}` | ` ({:.0f}, {:.0f}) 风险 {:.1f}` |
| `BotCommand.cpp` | 905 | `noted {} death(s) at map {} ({:.0f}, {:.0f})` | `已记录 {} 次死亡，地图 {} ({:.0f}, {:.0f})` |
| `BotCommand.cpp` | 915 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 939 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 953 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 966 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 982 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotCommand.cpp` | 995 | `itemfit: bot {} is not online.` | `装备适配：机器人 {} 不在线。` |
| `BotCommand.cpp` | 1006 | `itemfit: item {} unknown.` | `装备适配：未知物品 {}。` |
| `BotCommand.cpp` | 1009 | `itemfit: item={} class={} sub={} inv={} kitFit={:.0f} total={:.0f}` | `装备适配：物品={} 职业={} 子类={} 背包={} 套装适配={:.0f} 总计={:.0f}` |
| `BotCommand.cpp` | 1050 | `BotRoleRoster: declared rows={} tank={} healer={} dps={}` | `BotRoleRoster: 已声明行数={} 坦克={} 治疗={} 输出={}` |
| `BotCommand.cpp` | 1052 | `BotRoleRoster: live online={} tank={} healer={} dps={} declared/live mismatches={}` | `BotRoleRoster: 实时在线={} 坦克={} 治疗={} 输出={} 声明与在线不符={}` |
| `BotCommand.cpp` | 1055 | `BotRoleRoster: no rows yet -- login falls back to the SpecBalance heuristics; run .botcmd rolesrebalance to declare the roster.` | `BotRoleRoster: 尚无记录——登录时将回退到 SpecBalance 启发式规则；请执行 .botcmd rolesrebalance 声明花名册。` |
| `BotCommand.cpp` | 1072 | `BotRoleRoster: no companion characters found under coa_bot_accounts.` | `BotRoleRoster: coa_bot_accounts 下未找到队友角色。` |
| `BotCommand.cpp` | 1141 | `BotRoleRoster: plan candidates={} rows={} tank={} healer={} dps={} skipped={} batch={}` | `BotRoleRoster: 计划 候选={} 行数={} 坦克={} 治疗={} 输出={} 跳过={} 批次={}` |
| `BotCommand.cpp` | 1144 | `BotRoleRoster: excluded classes {} -- dropped {} candidate(s) and {} stale row(s).` | `BotRoleRoster: 已排除职业 {}——移除 {} 个候选和 {} 条过期记录。` |
| `BotCommand.cpp` | 1147 | `BotRoleRoster: ` | `BotRoleRoster: ` |
| `BotCommand.cpp` | 1150 | `BotRoleRoster: dry run -- nothing written.` | `BotRoleRoster: 试运行——未写入任何数据。` |
| `BotCommand.cpp` | 1155 | `BotRoleRoster: the plan is empty -- refusing to wipe coa_bot_role.` | `BotRoleRoster: 计划为空——拒绝清空 coa_bot_role。` |
| `BotCommand.cpp` | 1234 | `BotRoleRoster: declared {} rows, wrote {}, removed {} -- coa_bot_role now {} row(s) tank={} healer={} dps={} (apply on next login/rebalance).` | `BotRoleRoster: 已声明 {} 行，写入 {}，移除 {}——coa_bot_role 现有 {} 行 坦克={} 治疗={} 输出={}（下次登录/重平衡时生效）。` |
| `BotCommand.cpp` | 1241 | `BotRoleRoster: NOT CONVERGED -- plan {} (tank {} healer {} dps {}) but the table holds {} (tank {} healer {} dps {}). Check the server log.` | `BotRoleRoster: 未收敛——计划 {}（坦克 {} 治疗 {} 输出 {}），但表中为 {}（坦克 {} 治疗 {} 输出 {}）。请检查服务器日志。` |
| `BotCommand.cpp` | 1268 | `purgeexcluded: no class is excluded (AiPlayerbot.ExcludedBotClasses / CoaBots.ExcludedBotClasses are empty).` | `清理排除职业：没有排除任何职业（AiPlayerbot.ExcludedBotClasses / CoaBots.ExcludedBotClasses 为空）。` |
| `BotCommand.cpp` | 1277 | `purgeexcluded: no companion character of class {} is left.` | `清理排除职业：职业 {} 已无剩余队友角色。` |
| `BotCommand.cpp` | 1321 | `purgeexcluded: class {} -- {} companion(s) found, {} left their party, {} logged out, roster rows deleted, {} character(s) deleted.` | `清理排除职业：职业 {}——找到 {} 个队友，{} 个离开队伍，{} 个已登出，花名册记录已删除，{} 个角色已删除。` |
| `BotCommand.cpp` | 1325 | `purgeexcluded: characters stay on disk; run 'purgeexcluded delete' to remove them too.` | `清理排除职业：角色仍保留在磁盘上；执行 'purgeexcluded delete' 可一并删除。` |
| `BotCommand.cpp` | 1335 | `roleswitch: unknown role '{}' (tank\|healer\|dps).` | `切换定位：未知定位 '{}'（tank\|healer\|dps）。` |
| `BotCommand.cpp` | 1350 | `roleswitch: guid {} is not an online companion.` | `切换定位：guid {} 不是在线队友。` |
| `BotCommand.cpp` | 1367 | `BotMgr: guid {} set to manual command Follow.` | `BotMgr: guid {} 已设为手动命令 跟随。` |
| `BotCommand.cpp` | 1375 | `BotMgr: guid {} set to manual command Stay.` | `BotMgr: guid {} 已设为手动命令 停留。` |
| `BotCommand.cpp` | 1383 | `BotMgr: guid {} attack stopped, manual command reset.` | `BotMgr: guid {} 已停止攻击，手动命令已重置。` |
| `BotCommand.cpp` | 1398 | `This command can only be used in-game.` | `此命令只能在游戏内使用。` |
| `BotCommand.cpp` | 1405 | `You are not in a group.` | `你不在队伍中。` |
| `BotCommand.cpp` | 1411 | `Only the group leader can set formation.` | `只有队长可以设置队形。` |
| `BotCommand.cpp` | 1417 | `Bot formation set to: {}` | `机器人队形已设为：{}` |
| `BotCommand.cpp` | 1439 | `Command only available in-game.` | `此命令只能在游戏内使用。` |
| `BotCommand.cpp` | 1446 | `You are not in a group.` | `你不在队伍中。` |
| `BotCommand.cpp` | 1452 | `Only the group leader can toggle auto-dungeon mode.` | `只有队长可以切换自动地下城模式。` |
| `BotCommand.cpp` | 1458 | `Auto-dungeon mode: {}` | `自动地下城模式：{}` |
| `BotCommand.cpp` | 1485 | `BotMgr: guid {} BotAI suspended.` | `BotMgr: guid {} 的机器人 AI 已暂停。` |
| `BotCommand.cpp` | 1493 | `BotMgr: guid {} BotAI resumed.` | `BotMgr: guid {} 的机器人 AI 已恢复。` |
| `BotCommand.cpp` | 1526 | `DynamicEncounters: debug logging {}.` | `动态遭遇：调试日志 {}。` |
| `BotCommand.cpp` | 1546 | `DynamicEncounters: cooldowns reset.` | `动态遭遇：冷却已重置。` |
| `BotCommand.cpp` | 1563 | `Usage: .botcmd encounter validate <botGuidLow>` | `用法：.botcmd encounter validate <机器人低 guid>` |
| `BotCommand.cpp` | 1569 | `Bot {} cleanup validation: {} ({})` | `机器人 {} 清理校验：{} ({})` |
| `BotCommand.cpp` | 1577 | `DynamicEncounters: configuration reloaded.` | `动态遭遇：配置已重新加载。` |
| `BotCommand.cpp` | 1594 | `Usage: .botcmd encounter bot <botGuidLow>` | `用法：.botcmd encounter bot <机器人低 guid>` |
| `BotCommand.cpp` | 1598 | `Bot {}: {}` | `机器人 {}：{}` |
| `BotCommand.cpp` | 1617 | `Usage: .botcmd encounter memory [playerGuidLow]` | `用法：.botcmd encounter memory [玩家低 guid]` |
| `BotCommand.cpp` | 1633 | `DynamicEncounters: stopped {} active encounter(s).` | `动态遭遇：已停止 {} 个进行中的遭遇。` |
| `BotCommand.cpp` | 1654 | `Usage: .botcmd encounter start <assassin\|watcher\|skirmish\|ambush\|bounty\|nemesis\|duel\|caravan\|deserter\|hunter_prey\|rival_party\|rare_hunter\|mystery> [playerNameOrGuid]` | `用法：.botcmd encounter start <assassin\|watcher\|skirmish\|ambush\|bounty\|nemesis\|duel\|caravan\|deserter\|hunter_prey\|rival_party\|rare_hunter\|mystery> [玩家名或 guid]` |
| `BotCommand.cpp` | 1677 | `DynamicEncounters: target/anchor player not found online.` | `动态遭遇：未找到在线的目标/锚点玩家。` |
| `BotCommand.cpp` | 1689 | `Usage: .botcmd encounter <status\|list\|bot\|validate\|memory\|start\|stop\|debug\|cooldown\|reload>` | `用法：.botcmd encounter <status\|list\|bot\|validate\|memory\|start\|stop\|debug\|cooldown\|reload>` |
| `BotCommand.cpp` | 1704 | `BotDialogue: pools active beats={}, debug={}` | `BotDialogue: 对话池 活跃台词={}，调试={}` |
| `BotCommand.cpp` | 1707 | `Usage: .botcmd dialogue <reload\|debug on/off\|say <beat>\|status>` | `用法：.botcmd dialogue <reload\|debug on/off\|say <beat>\|status>` |
| `BotCommand.cpp` | 1716 | `BotDialogue: reloaded data pools. Total active beats: {}` | `BotDialogue: 已重新加载对话数据。活跃台词总数：{}` |
| `BotCommand.cpp` | 1728 | `BotDialogue: debug logging {}` | `BotDialogue: 调试日志 {}` |
| `BotCommand.cpp` | 1740 | `BotDialogue: unknown beat '{}'` | `BotDialogue: 未知台词 '{}'` |
| `BotCommand.cpp` | 1753 | `BotDialogue: select a bot or player first.` | `BotDialogue: 请先选择一个机器人或玩家。` |
| `BotCommand.cpp` | 1765 | `BotDialogue: emit beat '{}' -> {}` | `BotDialogue: 触发台词 '{}' -> {}` |
| `BotCommand.cpp` | 1770 | `Usage: .botcmd dialogue <reload\|debug on/off\|say <beat>\|status>` | `用法：.botcmd dialogue <reload\|debug on/off\|say <beat>\|status>` |
| `BotEconomy.cpp` | 1235 | `Limits can be set for resources (trade goods) only.` | `只能为资源类物品（贸易商品）设置上限。` |
| `BotEconomy.cpp` | 1243 | `Limit of {} removed.` | `已移除 {} 的上限。` |
| `BotEconomy.cpp` | 1251 | `The guild bank keeps {} of {}; the surplus is sold by the bots.` | `公会银行保留 {} 个 {}，多余的将由机器人出售。` |
| `BotEconomy.cpp` | 1326 | `Cancelled {} gold order(s).` | `已取消 {} 个金币订单。` |
| `BotEconomy.cpp` | 1353 | `{} will earn {} for the guild.` | `{} 将为公会赚取 {}。` |
| `BotEconomy.cpp` | 1552 | `Economy: {}, {}. Looked at {} bots, {} with something to sell; journal rows written: {}.` | `经济：{}，{}。检查了 {} 个机器人，其中 {} 个有物品可卖；写入日志 {} 条。` |
| `BotEconomy.cpp` | 1555 | `Stock: {} guild(s) with limits, {} surplus run(s) now.` | `库存：{} 个公会设有上限，当前有 {} 次余量处理。` |
| `BotEconomy.cpp` | 1556 | `Trips: {} bots on their way, {} waiting; trips made {}; listed {} auction(s); {} vendor sale(s); earned {}, paid to guilds {}; no auctioneer on the map: {}; gave up: {}.` | `行程：{} 个机器人在途中，{} 个等待；已完成行程 {}；上架拍卖 {} 件；出售给商人 {} 件；收入 {}，交给公会 {}；地图上无拍卖师：{}；放弃：{}。` |
| `BotEconomy.cpp` | 1559 | `Would sell to vendors: {}; to the auction: {}. Auctions known to the market cache: {} items. Protected items: {}.` | `卖给商人：{}；拍卖：{}。市场缓存已知拍卖：{} 件物品。受保护物品：{}。` |
| `BotEconomy.cpp` | 1569 | `No online player with guid {}.` | `找不到 guid 为 {} 的在线玩家。` |
| `BotEconomy.cpp` | 1581 | `No online player with guid {}.` | `找不到 guid 为 {} 的在线玩家。` |
| `BotEconomy.cpp` | 1585 | `{} reply line(s) for the guild bank:` | `公会银行回复共 {} 行：` |
| `BotEconomy.cpp` | 1596 | `No online player with guid {}.` | `找不到 guid 为 {} 的在线玩家。` |
| `BotEconomy.cpp` | 1607 | `No bot is on a trip to town right now.` | `当前没有机器人在前往城镇的途中。` |
| `BotEconomy.cpp` | 1613 | `  {} (guid {}): {:.0f} yd from the auctioneers, {} s on the way{}{}{}` | ` {}（guid {}）：距拍卖师 {:.0f} 码，已行进 {} 秒{}{}{}` |
| `BotEconomy.cpp` | 1625 | `BotMgr: no online bot with guid {}.` | `BotMgr: 没有 guid 为 {} 的在线机器人。` |
| `BotEconomy.cpp` | 1631 | `{} would sell {} line(s):` | `{} 将出售 {} 行：` |
| `BotEconomy.cpp` | 1636 | `  {} x{} -> {} ({}), {} each ({}), {}` | ` {} x{} -> {}（{}），单价 {}（{}），{}` |
| `BotEconomy.cpp` | 1639 | `Total: {}.` | `总计：{}。` |
| `BotEconomy.cpp` | 1648 | `No item with id {}.` | `没有 id 为 {} 的物品。` |
| `BotEconomy.cpp` | 1655 | `Item {} is protected: bots will never sell it.` | `物品 {} 受保护：机器人绝不会出售它。` |
| `BotEconomy.cpp` | 1661 | `Item {} is no longer protected.` | `物品 {} 不再受保护。` |
| `BotEconomy.cpp` | 1675 | `The journal is empty.` | `日志为空。` |
| `BotEconomy.cpp` | 1681 | `{} {}: item {} x{} -> {} ({}), {} each{}` | `{} {}：物品 {} x{} -> {}（{}），单价 {}{}` |
| `BotEconomy.cpp` | 1687 | `Usage: .botcmd economy [status \| trips \| goldorder <player guid> <gold> \| stock <player guid> \| stocklimit <player guid> <item> <keep, -1 clears> \| plan <bot guid> \| journal [n] \| protect <item id> \| unprotect <item id>]` | `用法：.botcmd economy [status \| trips \| goldorder <玩家 guid> <金币> \| stock <玩家 guid> \| stocklimit <玩家 guid> <物品> <保留数量，-1 清除> \| plan <机器人 guid> \| journal [n] \| protect <物品 id> \| unprotect <物品 id>]` |
| `BotGear.cpp` | 364 | `Bot gear: {} bots pending; one idle online bot per 2 seconds.` | `机器人装备：{} 个机器人待处理；每 2 秒处理一个空闲的在线机器人。` |
| `BotGear.cpp` | 371 | `Bot gear: pending repairs cancelled; completed repairs are kept.` | `机器人装备：已取消待处理的修整；已完成的修整保留。` |
| `BotGear.cpp` | 376 | `Usage: .fixbotgear [status\|cancel]` | `用法：.fixbotgear [status\|cancel]` |
| `BotGear.cpp` | 381 | `Bot gear: cannot start without VanityCollection.dbc.` | `机器人装备：缺少 VanityCollection.dbc，无法启动。` |
| `BotGear.cpp` | 404 | `Bot gear: {} bots queued. Busy bots wait; queue survives restarts. Use status or cancel.` | `机器人装备：已排队 {} 个机器人。忙碌的机器人会等待，队列在重启后保留。可用 status 或 cancel 查看或取消。` |
| `BotMgr.cpp` | 519 | `BotMgr: no legacy accounts match the configured prefix; nothing to adopt.` | `BotMgr: 没有符合配置前缀的旧账号，无需接管。` |
| `BotMgr.cpp` | 559 | `BotMgr: adopted {} of {} matching legacy bot account(s); {} skipped (already registered, not module-created, or the invoking account).` | `BotMgr: 已接管 {} 个匹配的旧机器人账号（共 {} 个）；跳过 {} 个（已注册、非模块创建或为当前账号）。` |
| `BotMgr.cpp` | 564 | `BotMgr: dry run - {} account(s) match the prefix and are not registered yet, {} skipped.` | `BotMgr: 试运行——{} 个账号符合前缀且尚未注册，跳过 {} 个。` |
| `BotMgr.cpp` | 569 | `  ... and {} more.` | ` ……还有 {} 个。` |
| `BotMgr.cpp` | 570 | `BotMgr: pass 'confirm' to register these accounts ('.botcmd adoptbots confirm').` | `BotMgr: 使用 'confirm' 注册这些账号（'.botcmd adoptbots confirm'）。` |
| `BotMgr.cpp` | 799 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotMgr.cpp` | 810 | `BotMgr: guid {} is already logged in; reusing its companion session.` | `BotMgr: guid {} 已登录，复用其队友会话。` |
| `BotMgr.cpp` | 817 | `BotMgr: login for guid {} is already pending.` | `BotMgr: guid {} 已在登录队列中。` |
| `BotMgr.cpp` | 823 | `Benchmark population cap reached` | `已达到基准测试人口上限` |
| `BotMgr.cpp` | 828 | `BotMgr: guid {} is already online outside the companion manager.` | `BotMgr: guid {} 已在队友管理器之外在线。` |
| `BotMgr.cpp` | 836 | `BotMgr: no character with guid {} found in the character cache.` | `BotMgr: 角色缓存中找不到 guid {} 的角色。` |
| `BotMgr.cpp` | 857 | `BotMgr: character guid {} is class {}, which is excluded from the companion pool; refusing to spawn it.` | `BotMgr: 角色 guid {} 的职业 {} 已被排除出队友池，拒绝生成。` |
| `BotMgr.cpp` | 872 | `BotMgr: character guid {} belongs to account {}, which is not a registered companion account; refusing to drive it as a bot.` | `BotMgr: 角色 guid {} 属于账号 {}，该账号不是已注册的队友账号，拒绝将其作为机器人驱动。` |
| `BotMgr.cpp` | 885 | `BotMgr: account {} already has a live client session; refusing to spawn character {} as a companion.` | `BotMgr: 账号 {} 已有活跃客户端会话，拒绝将角色 {} 作为队友生成。` |
| `BotMgr.cpp` | 974 | `BotMgr: login query issued for guid {}, watch the server log for the result.` | `BotMgr: 已为 guid {} 发出登录查询，结果请查看服务器日志。` |
| `BotMgr.cpp` | 1635 | `BotMgr: no active bot session for guid {} (spawn it first).` | `BotMgr: guid {} 没有活跃的机器人会话（请先生成）。` |
| `BotMgr.cpp` | 1643 | `BotMgr: bot session for guid {} has no Player yet (login still pending?).` | `BotMgr: guid {} 的机器人会话尚无 Player（登录仍未完成？）。` |
| `BotMgr.cpp` | 1650 | `BotMgr: bot '{}' has no pending group invite -- invite it first from a real client.` | `BotMgr: 机器人 '{}' 没有待处理的组队邀请——请先由真实客户端邀请它。` |
| `BotMgr.cpp` | 1657 | `BotMgr: accept-invite issued for bot '{}', check .group list to confirm.` | `BotMgr: 已为机器人 '{}' 发出接受邀请指令，可用 .group list 确认。` |
| `BotMgr.cpp` | 1666 | `BotMgr: no active bot session for guid {} (spawn it first).` | `BotMgr: guid {} 没有活跃的机器人会话（请先生成）。` |
| `BotMgr.cpp` | 1674 | `BotMgr: bot session for guid {} has no Player yet (login still pending?).` | `BotMgr: guid {} 的机器人会话尚无 Player（登录仍未完成？）。` |
| `BotMgr.cpp` | 1681 | `BotMgr: bot '{}' is already in a guild (id {}, '{}').` | `BotMgr: 机器人 '{}' 已在公会中（id {}，'{}'）。` |
| `BotMgr.cpp` | 1689 | `BotMgr: bot '{}' has no pending guild invite -- invite it first.` | `BotMgr: 机器人 '{}' 没有待处理的公会邀请——请先邀请它。` |
| `BotMgr.cpp` | 1698 | `BotMgr: accept-guild-invite succeeded for bot '{}', joined guild '{}' (id {}).` | `BotMgr: 机器人 '{}' 已接受公会邀请，加入公会 '{}'（id {}）。` |
| `BotMgr.cpp` | 1701 | `BotMgr: accept-guild-invite failed for bot '{}'.` | `BotMgr: 机器人 '{}' 接受公会邀请失败。` |
| `BotMgr.cpp` | 1711 | `BotMgr: no active bot session for guid {} (spawn it first).` | `BotMgr: guid {} 没有活跃的机器人会话（请先生成）。` |
| `BotMgr.cpp` | 1719 | `BotMgr: bot session for guid {} has no Player yet (login still pending?).` | `BotMgr: guid {} 的机器人会话尚无 Player（登录仍未完成？）。` |
| `BotMgr.cpp` | 1727 | `BotMgr: bot '{}' is not in a guild.` | `BotMgr: 机器人 '{}' 不在任何公会中。` |
| `BotMgr.cpp` | 1734 | `BotMgr: guild invite for '{}' issued by '{}' (guild '{}').` | `BotMgr: 已由 '{}' 向 '{}' 发出公会邀请（公会 '{}'）。` |
| `BotMgr.cpp` | 1744 | `BotMgr: no active bot session for guid {} (spawn it first).` | `BotMgr: guid {} 没有活跃的机器人会话（请先生成）。` |
| `BotMgr.cpp` | 1752 | `BotMgr: bot session for guid {} has no Player yet.` | `BotMgr: guid {} 的机器人会话尚无 Player。` |
| `BotMgr.cpp` | 1759 | `BotMgr: bot '{}' is already in guild '{}' (id {}).` | `BotMgr: 机器人 '{}' 已在公会 '{}' 中（id {}）。` |
| `BotMgr.cpp` | 1767 | `BotMgr: guild name cannot be empty.` | `BotMgr: 公会名称不能为空。` |
| `BotMgr.cpp` | 1774 | `BotMgr: guild with name '{}' already exists.` | `BotMgr: 名称 '{}' 的公会已存在。` |
| `BotMgr.cpp` | 1783 | `BotMgr: failed to create guild '{}' for bot '{}'.` | `BotMgr: 未能为机器人 '{}' 创建公会 '{}'。` |
| `BotMgr.cpp` | 1791 | `BotMgr: bot '{}' created guild '{}' (id {}).` | `BotMgr: 机器人 '{}' 创建了公会 '{}'（id {}）。` |
| `BotMgr.cpp` | 1803 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 1811 | `BotMgr: bot session for guid {} has no Player yet.` | `BotMgr: guid {} 的机器人会话尚无 Player。` |
| `BotMgr.cpp` | 1820 | `BotMgr: bot '{}' keeps its profession tools; item {} was not deposited.` | `BotMgr: 机器人 '{}' 保留了专业技能工具；物品 {} 未存入。` |
| `BotMgr.cpp` | 1829 | `BotMgr: bot '{}' is not in a guild.` | `BotMgr: 机器人 '{}' 不在任何公会中。` |
| `BotMgr.cpp` | 1838 | `BotMgr: guild '{}' has no bank tabs.` | `BotMgr: 公会 '{}' 没有公会银行标签页。` |
| `BotMgr.cpp` | 1938 | `BotMgr: bot '{}' deposited {}x item {} into guild bank.` | `BotMgr: 机器人 '{}' 向公会银行存入了 {}x 物品 {}。` |
| `BotMgr.cpp` | 1941 | `BotMgr: bot '{}' has no item {} in inventory to deposit.` | `BotMgr: 机器人 '{}' 背包中没有可存入的物品 {}。` |
| `BotMgr.cpp` | 1972 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 1980 | `BotMgr: bot session for guid {} has no Player yet.` | `BotMgr: guid {} 的机器人会话尚无 Player。` |
| `BotMgr.cpp` | 1988 | `BotMgr: bot '{}' is not in a guild.` | `BotMgr: 机器人 '{}' 不在任何公会中。` |
| `BotMgr.cpp` | 2018 | `BotMgr: bot '{}' withdrew {}x item {} from guild bank.` | `BotMgr: 机器人 '{}' 从公会银行取出了 {}x 物品 {}。` |
| `BotMgr.cpp` | 2021 | `BotMgr: item {} not found in guild bank (or no withdraw rights).` | `BotMgr: 公会银行中找不到物品 {}（或没有取款权限）。` |
| `BotMgr.cpp` | 2041 | `BotMgr: bot '{}' is not in a guild.` | `BotMgr: 机器人 '{}' 不在任何公会中。` |
| `BotMgr.cpp` | 2051 | `BotMgr: bot '{}' has no money to deposit.` | `BotMgr: 机器人 '{}' 没有可存入的金币。` |
| `BotMgr.cpp` | 2057 | `BotMgr: bot '{}' deposited {} copper into guild bank.` | `BotMgr: 机器人 '{}' 向公会银行存入了 {} 铜币。` |
| `BotMgr.cpp` | 2072 | `BotMgr: bot '{}' is not in a guild.` | `BotMgr: 机器人 '{}' 不在任何公会中。` |
| `BotMgr.cpp` | 2082 | `BotMgr: bot '{}' withdrew {} copper from guild bank.` | `BotMgr: 机器人 '{}' 从公会银行取出了 {} 铜币。` |
| `BotMgr.cpp` | 2084 | `BotMgr: failed to withdraw {} copper (not enough funds or limit reached).` | `BotMgr: 取出 {} 铜币失败（余额不足或已达上限）。` |
| `BotMgr.cpp` | 2120 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 2127 | `BotMgr: bot session for guid {} has no Player yet.` | `BotMgr: guid {} 的机器人会话尚无 Player。` |
| `BotMgr.cpp` | 2134 | `BotMgr: bot '{}' is not in a guild.` | `BotMgr: 机器人 '{}' 不在任何公会中。` |
| `BotMgr.cpp` | 2154 | `BotMgr: guildgather complete -- bot '{}' deposited all {}x item {} immediately from inventory.` | `BotMgr: 公会采集完成——机器人 '{}' 已立即从背包存入全部 {}x 物品 {}。` |
| `BotMgr.cpp` | 2188 | `BotMgr: guildgather order placed for bot '{}': need {}x item {} (already deposited {}x).` | `BotMgr: 已为机器人 '{}' 下达公会采集订单：需要 {}x 物品 {}（已存入 {}x）。` |
| `BotMgr.cpp` | 2200 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotMgr.cpp` | 2208 | `BotMgr: '{}' is not in a guild -- gather orders only look at guild-mate bots.` | `BotMgr: '{}' 不在任何公会中——采集订单只会找同公会的机器人。` |
| `BotMgr.cpp` | 2233 | `BotMgr: no online guild-mate bot found to gather item {}.` | `BotMgr: 找不到在线的同公会机器人去采集物品 {}。` |
| `BotMgr.cpp` | 2369 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotMgr.cpp` | 2377 | `BotMgr: '{}' is not in a guild -- crafting orders only look at guild-mate bots.` | `BotMgr: '{}' 不在任何公会中——制作订单只会找同公会的机器人。` |
| `BotMgr.cpp` | 2386 | `BotMgr: no known recipe produces item {}.` | `BotMgr: 没有已知配方可以制作物品 {}。` |
| `BotMgr.cpp` | 2421 | `BotMgr: no online guild-mate bot knows a recipe for item {}.` | `BotMgr: 没有在线的同公会机器人会制作物品 {}。` |
| `BotMgr.cpp` | 2428 | `BotMgr: craft order placed -- bot '{}' will craft {}x item {} for '{}' (spell {}).` | `BotMgr: 已下达制作订单——机器人 '{}' 将为 '{}' 制作 {}x 物品 {}（法术 {}）。` |
| `BotMgr.cpp` | 2648 | `BotMgr: recipe coverage across {} online bot(s) (live sSpellMgr/HasSpell data, not the stale spell_dbc SQL export):` | `BotMgr: 共 {} 个在线机器人的配方覆盖情况（实时 sSpellMgr/HasSpell 数据，非过期的 spell_dbc SQL 导出）：` |
| `BotMgr.cpp` | 2653 | `  {}: {} distinct craftable item(s)` | ` {}：{} 种可制作物品` |
| `BotMgr.cpp` | 2655 | `  (custom/unresolved skill line): {} distinct craftable item(s)` | ` （自定义/未解析的技能线）：{} 种可制作物品` |
| `BotMgr.cpp` | 2771 | `BotMgr: no active bot session for guid {} (spawn it first).` | `BotMgr: guid {} 没有活跃的机器人会话（请先生成）。` |
| `BotMgr.cpp` | 2779 | `BotMgr: bot session for guid {} has no Player yet (login still pending?).` | `BotMgr: guid {} 的机器人会话尚无 Player（登录仍未完成？）。` |
| `BotMgr.cpp` | 2799 | `BotMgr: '{}' invited '{}' -- check .botcmd acceptinvite on the target if it's another bot.` | `BotMgr: '{}' 已邀请 '{}'——如果对方是机器人，请在目标上执行 .botcmd acceptinvite 确认。` |
| `BotMgr.cpp` | 2809 | `BotMgr: no active bot session for guid {} (spawn it first).` | `BotMgr: guid {} 没有活跃的机器人会话（请先生成）。` |
| `BotMgr.cpp` | 2816 | `BotMgr: bot '{}' is already dead.` | `BotMgr: 机器人 '{}' 已经死亡。` |
| `BotMgr.cpp` | 2823 | `BotMgr: bot '{}' killed.` | `BotMgr: 已杀死机器人 '{}'。` |
| `BotMgr.cpp` | 2837 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 2870 | `BotMgr: bot '{}' despawned.` | `BotMgr: 机器人 '{}' 已移除。` |
| `BotMgr.cpp` | 2913 | `BotMgr: deleted 0 custom race bot(s).` | `BotMgr: 已删除 0 个自定义种族机器人。` |
| `BotMgr.cpp` | 2940 | `BotMgr: deleted {} custom race bot(s).` | `BotMgr: 已删除 {} 个自定义种族机器人。` |
| `BotMgr.cpp` | 2963 | `BotMgr: no bot-hosting accounts found, nothing to purge.` | `BotMgr: 未找到机器人托管账号，无需清理。` |
| `BotMgr.cpp` | 3007 | `BotMgr: purged {} bot character(s) and {} bot account(s). Use .botcmd spawnrandom or .botcmd spawnleveled to create a fresh population.` | `BotMgr: 已清理 {} 个机器人角色和 {} 个机器人账号。可使用 .botcmd spawnrandom 或 .botcmd spawnleveled 重新生成一批。` |
| `BotMgr.cpp` | 3017 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotMgr.cpp` | 3023 | `BotMgr: auras on '{}' (guid {}), health {}/{} (mana {}/{}):` | `BotMgr: '{}'（guid {}）的光环，生命 {}/{}（法力 {}/{}）：` |
| `BotMgr.cpp` | 3027 | `  Intellect={:.2f} Spirit={:.2f} manaRegenFlat={:.4f} manaRegenInterruptedFlat={:.4f} inCombat={}` | ` 智力={:.2f} 精神={:.2f} 固定法力回复={:.4f} 施法打断法力回复={:.4f} 战斗中={}` |
| `BotMgr.cpp` | 3032 | `  meleeCrit={:.4f}% offhandCrit={:.4f}% rangedCrit={:.4f}% expertise={} offhandExpertise={} ratingMultCritMelee={:.4f}` | ` 近战暴击={:.4f}% 副手暴击={:.4f}% 远程暴击={:.4f}% 精准={} 副手精准={} 近战暴击等级系数={:.4f}` |
| `BotMgr.cpp` | 3040 | `  rangedWeaponEquipped={} mainWeaponEquipped={}` | ` 已装备远程武器={} 已装备主手武器={}` |
| `BotMgr.cpp` | 3053 | `  [{}] '{}' stacks={} duration={}ms{}` | ` [{}] '{}' 层数={} 持续={}ms{}` |
| `BotMgr.cpp` | 3063 | `  (no auras)` | ` （无光环）` |
| `BotMgr.cpp` | 3074 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotMgr.cpp` | 3082 | `BotMgr: ran '{}' as '{}', ParseCommands returned {}.` | `BotMgr: 已以 '{}' 身份执行 '{}'，ParseCommands 返回 {}。` |
| `BotMgr.cpp` | 3091 | `BotMgr: no online player with guid {} found.` | `BotMgr: 找不到 guid 为 {} 的在线玩家。` |
| `BotMgr.cpp` | 3099 | `  HasSpell({}) = {}` | ` 是否学会法术({}) = {}` |
| `BotMgr.cpp` | 3109 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 3131 | `BotMgr: no hostile unit found within {} yards of '{}'.` | `BotMgr: 在 '{}' 周围 {} 码内未找到敌对单位。` |
| `BotMgr.cpp` | 3143 | `BotMgr: bot '{}' is now attacking '{}' (Attack() returned {}).` | `BotMgr: 机器人 '{}' 正在攻击 '{}'（Attack() 返回 {}）。` |
| `BotMgr.cpp` | 3153 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 3226 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 3250 | `BotMgr: no active bot session for guid {}.` | `BotMgr: guid {} 没有活跃的机器人会话。` |
| `BotMgr.cpp` | 4082 | `Bot gear: repaired '{}' using level-appropriate equipment.` | `机器人装备：已使用符合等级的装备修整 '{}'。` |
| `BotRoleSwitch.cpp` | 92 | `BotRoleSwitch: refuse '{}': only companions may switch roles.` | `BotRoleSwitch: 拒绝 '{}'：只有队友可以切换定位。` |
| `BotRoleSwitch.cpp` | 110 | `BotRoleSwitch: '{}' is in combat; no switch.` | `BotRoleSwitch: '{}' 正在战斗中，无法切换。` |
| `BotRoleSwitch.cpp` | 120 | `BotRoleSwitch: class {} has no {} spec.` | `BotRoleSwitch: 职业 {} 没有 {} 专精。` |
| `BotRoleSwitch.cpp` | 162 | `BotRoleSwitch: switch for '{}' FAILED (wanted spec {}, got {}); rolled back.` | `BotRoleSwitch: '{}' 切换失败（期望专精 {}，实际 {}），已回滚。` |
| `BotRoleSwitch.cpp` | 186 | `BotRoleSwitch: '{}' -> {} (spec {}) in {} ms.` | `BotRoleSwitch: '{}' -> {}（专精 {}），耗时 {} 毫秒。` |
| `BotSpawnRandom.cpp` | 1094 | `BotMgr: failed to create bot-hosting account '{}'.` | `BotMgr: 创建机器人托管账号 '{}' 失败。` |
| `BotSpawnRandom.cpp` | 1109 | `BotMgr: created bot-hosting account '{}' but it never became visible, giving up on it.` | `BotMgr: 已创建机器人托管账号 '{}'，但它一直未生效，已放弃。` |
| `BotSpawnRandom.cpp` | 1114 | `BotMgr: created bot-hosting account '{}' (id {}).` | `BotMgr: 已创建机器人托管账号 '{}'（id {}）。` |
| `BotSpawnRandom.cpp` | 1319 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotSpawnRandom.cpp` | 1331 | `BotMgr: clamping requested {} bots to the configured max of {} (CoaBots.RandomSpawn.MaxCount).` | `BotMgr: 请求生成 {} 个机器人，已限制为配置的上限 {}（CoaBots.RandomSpawn.MaxCount）。` |
| `BotSpawnRandom.cpp` | 1338 | `BotMgr: nothing to do (count is 0).` | `BotMgr: 无需操作（数量为 0）。` |
| `BotSpawnRandom.cpp` | 1348 | `BotMgr: no usable template characters found (need at least one template character per class, not on account 1).` | `BotMgr: 未找到可用的模板角色（每个职业至少需要一个不在账号 1 上的模板角色）。` |
| `BotSpawnRandom.cpp` | 1355 | `BotMgr: could not read the characters table schema, aborting.` | `BotMgr: 无法读取 characters 表结构，已中止。` |
| `BotSpawnRandom.cpp` | 1363 | `BotMgr: {} bot(s) already queued from an earlier request -- adding {} more to that queue.` | `BotMgr: 之前的请求已排队 {} 个机器人——再向该队列追加 {} 个。` |
| `BotSpawnRandom.cpp` | 1367 | `BotMgr: queued {} bot(s) for gradual spawn ({} every {}ms -- watch Server.log for progress). Spawning a large batch all at once used to crash the server.` | `BotMgr: 已排队 {} 个机器人逐步生成（每 {}ms 生成 {} 个——进度见 Server.log）。一次性生成大批机器人曾导致服务器崩溃。` |
| `BotSpawnRandom.cpp` | 1583 | `BotMgr: rejected bot creation request: {}.` | `BotMgr: 已拒绝机器人创建请求：{}。` |
| `BotSpawnRandom.cpp` | 1595 | `BotMgr: no usable template characters found (need at least one level 80+ character per class, not on account 1).` | `BotMgr: 未找到可用的模板角色（每个职业至少需要一个 80 级以上、不在账号 1 上的角色）。` |
| `BotSpawnRandom.cpp` | 1602 | `BotMgr: could not read the characters table schema, aborting.` | `BotMgr: 无法读取 characters 表结构，已中止。` |
| `BotSpawnRandom.cpp` | 1626 | `BotMgr: no template character of race {}'s faction found (need at least one level 80+ character of a matching-faction race, not on account 1).` | `BotMgr: 未找到种族 {} 所在阵营的模板角色（至少需要一个 80 级以上、同阵营种族且不在账号 1 上的角色）。` |
| `BotSpawnRandom.cpp` | 1639 | `BotMgr: race {} has no starting data for any available class -- skipped.` | `BotMgr: 种族 {} 没有任何可用职业的出生数据——已跳过。` |
| `BotSpawnRandom.cpp` | 1648 | `BotMgr: class {} is excluded from bot spawning by CoaBots.ExcludedBotClasses -- not spawned, not substituted.` | `BotMgr: 职业 {} 已被 CoaBots.ExcludedBotClasses 排除出机器人生成——不生成，也不替换。` |
| `BotSpawnRandom.cpp` | 1660 | `BotMgr: class {} has no level 80+ template character of race {}'s faction (not on account 1) or race {} cannot be that class -- skipped, not substituted.` | `BotMgr: 职业 {} 没有种族 {} 所在阵营的 80 级以上模板角色（不在账号 1 上），或种族 {} 不能选择该职业——已跳过，不替换。` |
| `BotSpawnRandom.cpp` | 1757 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotSpawnRandom.cpp` | 1815 | `BotMgr: spawnfleet created {} of {} class bots (race {}, level {}).` | `BotMgr: spawnfleet 已创建 {} / {} 个职业机器人（种族 {}，等级 {}）。` |
| `BotSpawnRandom.cpp` | 1822 | `BotMgr: spawnfleet -- no matching-faction template for class id(s): {}.` | `BotMgr: spawnfleet——以下职业 id 没有同阵营模板：{}。` |
| `BotSpawnRandom.cpp` | 1834 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotSpawnRandom.cpp` | 1843 | `BotMgr: spawncustom rejected: {}.` | `BotMgr: spawncustom 被拒绝：{}。` |
| `BotSpawnRandom.cpp` | 1865 | `BotMgr: spawncustom created and spawned {} of {} bots (level {}, class {}, spec {}).` | `BotMgr: spawncustom 已创建并生成 {} / {} 个机器人（等级 {}，职业 {}，专精 {}）。` |
| `BotSpawnRandom.cpp` | 2787 | `BotMgr: companions are switched off (CoaBots.Enable = 0).` | `BotMgr: 队友功能已关闭（CoaBots.Enable = 0）。` |
| `BotSpawnRandom.cpp` | 2796 | `BotMgr: clamping requested {} leveled bots to {}.` | `BotMgr: 请求生成 {} 个分级机器人，已限制为 {}。` |
| `BotSpawnRandom.cpp` | 2802 | `BotMgr: nothing to do (count is 0).` | `BotMgr: 无需操作（数量为 0）。` |
| `BotSpawnRandom.cpp` | 2810 | `BotMgr: no usable template characters found (need at least one level 80+ character per class, not on account 1).` | `BotMgr: 未找到可用的模板角色（每个职业至少需要一个 80 级以上、不在账号 1 上的角色）。` |
| `BotSpawnRandom.cpp` | 2817 | `BotMgr: could not read the characters table schema, aborting.` | `BotMgr: 无法读取 characters 表结构，已中止。` |
| `BotSpawnRandom.cpp` | 2825 | `BotMgr: {} leveled bot(s) already queued from an earlier request -- adding {} more.` | `BotMgr: 之前的请求已排队 {} 个分级机器人——再追加 {} 个。` |
| `BotSpawnRandom.cpp` | 2829 | `BotMgr: queued {} leveled bot(s) (levels per CoaBots.LeveledSpawn.Brackets) for gradual spawn ({} every {}ms -- watch Server.log for progress).` | `BotMgr: 已排队 {} 个分级机器人（等级按 CoaBots.LeveledSpawn.Brackets）逐步生成（每 {}ms 生成 {} 个——进度见 Server.log）。` |
| `training/TrainingArenaManager.cpp` | 590 | `dgroup: leader {} + {} members` | `dgroup: 队长 {} + {} 名成员` |
| `training/TrainingArenaManager.cpp` | 618 | `dgo: leader to map {} ({:.1f} {:.1f} {:.1f})` | `dgo: 队长前往地图 {} ({:.1f} {:.1f} {:.1f})` |
| `training/TrainingArenaManager.cpp` | 626 | `dauto: auto-dungeon {} for leader {}` | `dauto: 队长 {} 的自动地下城 {}` |
| `training/TrainingArenaManager.cpp` | 654 | `dheal: group restored ({} revived)` | `dheal: 队伍已恢复（复活 {} 人）` |
| `training/TrainingArenaManager.cpp` | 665 | `ddiff: dungeon difficulty {}` | `ddiff: 地下城难度 {}` |
| `training/TrainingArenaManager.cpp` | 673 | `dmove: leader to ({:.1f} {:.1f} {:.1f})` | `dmove: 队长移动至 ({:.1f} {:.1f} {:.1f})` |
| `training/TrainingArenaManager.cpp` | 681 | `dpull: nothing to pull` | `dpull: 没有可拉的目标` |
| `training/TrainingArenaManager.cpp` | 685 | `dpull: {} (entry {}, level {}) at {:.0f} yd` | `dpull: {}（entry {}，等级 {}）距离 {:.0f} 码` |
| `training/TrainingArenaManager.cpp` | 767 | `dfree: group disbanded` | `dfree: 队伍已解散` |
| `training/TrainingArenaManager.cpp` | 775 | `Training is disabled in server configuration.` | `服务器配置已禁用训练场功能。` |
| `training/TrainingArenaManager.cpp` | 804 | `Training actor ungrouped: guid={}` | `训练演员已离队：guid={}` |
| `training/TrainingArenaManager.cpp` | 844 | `Training equipment saved: guid={} gear={}` | `训练装备已保存：guid={} gear={}` |
| `training/TrainingArenaManager.cpp` | 863 | `Training equipment saved: guid={} gear={}` | `训练装备已保存：guid={} gear={}` |
| `training/TrainingArenaManager.cpp` | 887 | `Training bags cleared: guid={} removed={}` | `训练背包已清空：guid={} 已移除={}` |
| `training/TrainingArenaManager.cpp` | 899 | `Training actor created: guid={} class={}` | `训练演员已创建：guid={} class={}` |
| `training/TrainingArenaManager.cpp` | 905 | `{} bot={} scenario={} elapsed={}ms remaining={} state={} arena={} phase={} output={}` | `{} bot={} 场景={} 已耗时={}ms 剩余={} 状态={} 场地={} 阶段={} 输出={}` |
| `training/TrainingArenaManager.cpp` | 908 | `No training sessions.` | `没有训练场次。` |
| `training/TrainingArenaManager.cpp` | 925 | `Training stopped and participants returned.` | `训练已停止，参与者已返回。` |
| `training/TrainingArenaManager.cpp` | 937 | `Four actor bots selected for the next group scenario.` | `已为下一场团队场景选出四个演员机器人。` |
| `training/TrainingArenaManager.cpp` | 976 | `Prepared session queued to start.` | `已准备好训练场次并排队开始。` |
| `training/TrainingArenaManager.cpp` | 1096 | `Training queued: session={} batch={} seed={} runs={} report={}` | `训练已排队：场次={} 批次={} 种子={} 轮数={} 报告={}` |
| `world/WorldBrain.cpp` | 891 | `Bot '{}' (guid {}, level {}) map {} zone {} at ({:.0f}, {:.0f}, {:.0f}).` | `机器人 '{}'（guid {}，等级 {}）地图 {} 区域 {} 坐标 ({:.0f}, {:.0f}, {:.0f})。` |
| `world/WorldBrain.cpp` | 896 | `  WorldBrain: no state yet (grouped, in combat, or not ticked idle since login).` | `  WorldBrain：暂无状态（在队伍中、战斗中，或登录后空闲时尚未心跳）。` |
| `world/WorldBrain.cpp` | 902 | `  WorldGoal: {}{}` | `  世界目标：{}{}` |
| `world/WorldBrain.cpp` | 911 | `  Task #{}: {} -- phase {} for {}, utility {:.0f} ({}){}` | `  任务 #{}：{}——阶段 {}，已持续 {}，效用 {:.0f}（{}）{}` |
| `world/WorldBrain.cpp` | 917 | `  Clocks: phase budget {}; task deadline in {}. Heatmap: {}, {}.` | `  时钟：阶段预算 {}；任务截止还剩 {}。热力图：{}，{}。` |
| `world/WorldBrain.cpp` | 933 | `  Quest: {} - {} [{}{}]` | `  任务：{} - {} [{}{}]` |
| `world/WorldBrain.cpp` | 943 | `  Objective {}: {} via '{}' -- progress {}/{} (target entry {}, item {}), {} attempts, {} dry of {}, {} target failures, {} bad areas{}` | `  目标 {}：{} 通过 '{}'——进度 {}/{}（目标 entry {}，物品 {}），尝试 {} 次，空手 {} 次（共 {}），目标失败 {} 次，无效区域 {} 个{}` |
| `world/WorldBrain.cpp` | 954 | `  Area {}: entry {}, {} spawns, radius {:.0f}, {:.0f} yd away -- crowd {} bots ({} incoming), {} assigned` | `  区域 {}：entry {}，{} 个刷新点，半径 {:.0f}，距离 {:.0f} 码——聚集 {} 个机器人（{} 个赶来中），已分配 {} 个` |
| `world/WorldBrain.cpp` | 960 | `  Area trigger {} at ({:.0f}, {:.0f}), {:.0f} yd away.` | `  区域触发器 {} 位于 ({:.0f}, {:.0f})，距离 {:.0f} 码。` |
| `world/WorldBrain.cpp` | 968 | `  Bundled objectives:{}` | `  捆绑目标：{}` |
| `world/WorldBrain.cpp` | 972 | `  Quest npc: entry {} ({}), spawn {}, {:.0f} yd away.` | `  任务 NPC：entry {}（{}），刷新点 {}，距离 {:.0f} 码。` |
| `world/WorldBrain.cpp` | 976 | `  Destination ({:.0f}, {:.0f}), {:.0f} yd away.` | `  目的地 ({:.0f}, {:.0f})，距离 {:.0f} 码。` |
| `world/WorldBrain.cpp` | 984 | `  Reserved target: {} ({}{})` | `  已预留目标：{}（{}{}）` |
| `world/WorldBrain.cpp` | 991 | `  Task: none -- activity {} for another {}.` | `  任务：无——当前活动 {}，还需 {}。` |
| `world/WorldBrain.cpp` | 1003 | `  Route:{}` | `  路线：{}` |
| `world/WorldBrain.cpp` | 1013 | `  Failures:{}` | `  失败记录：{}` |
| `world/WorldBrain.cpp` | 1015 | `  Next planner evaluation: {}; opportunity: {}; session: {}{}.` | `  下次规划评估：{}；机会：{}；会话：{}{}。` |
| `world/WorldBrain.cpp` | 1027 | `  Last event ({} ago): {}` | `  最近事件（{} 前）：{}` |
| `world/WorldBrain.cpp` | 1030 | `  Metrics: quests accepted {}, completed {}, turned in {}, suspended {}, abandoned {}; objectives {}; kill targets {}; tasks {}/{} ok/failed; stuck {}; loops broken {} (detector: {}, last: {}); danger skipped {}; reservation conflicts {}; area switches {}; detours {}; helped {}, resurrected {}, parties {}.` | `  统计：接受任务 {}，完成任务 {}，交付任务 {}，暂停 {}，放弃 {}；目标 {}；击杀目标 {}；任务 {}/{} 成功/失败；卡住 {}；打破循环 {}（检测器：{}，最近：{}）；跳过危险点 {}；预留冲突 {}；切换区域 {}；绕路 {}；援助 {}，复活 {}，临时组队 {}。` |
| `world/WorldBrain.cpp` | 1045 | `QuestKB: {} quests ({} supported), {} loot-resolved items, {} giver spawns, {} hubs, {} area triggers (built in {} ms). Objective areas cached: {}.` | `QuestKB：{} 个任务（{} 个受支持），{} 个掉落已解析物品，{} 个发布者刷新点，{} 个枢纽，{} 个区域触发器（构建耗时 {} ms）。已缓存目标区域：{}。` |
| `world/WorldBrain.cpp` | 1060 | `Brains: {} ({} suspended). Tasks: none {}, objective {}, accept {}, turn-in {}, travel {}.` | `大脑：{} 个（{} 个已暂停）。任务：无 {}，目标 {}，接受 {}，交付 {}，移动 {}。` |
| `world/WorldBrain.cpp` | 1064 | `Phases: travel {}, search {}, approach {}, execute {}, combat {}, loot {}, verify {}, recover {}.` | `阶段：移动 {}，搜索 {}，接近 {}，执行 {}，战斗 {}，拾取 {}，验证 {}，恢复 {}。` |
| `world/WorldBrain.cpp` | 1070 | `Quests: accepted {}, completed {}, turned in {}, suspended {}, abandoned {}. Objectives: {} done ({} loot, {} use, {} explore), {} failed, {} counter increments.` | `任务：接受 {}，完成 {}，交付 {}，暂停 {}，放弃 {}。目标：完成 {}（{} 拾取，{} 使用，{} 探索），失败 {}，计数递增 {}。` |
| `world/WorldBrain.cpp` | 1074 | `Tasks: started {}, completed {}, failed {}, replans {}. Kill targets selected {}. Flights {}. Area switches {}. Detours {}. Loops broken {}. Danger waypoints skipped {}. Breaks {}.` | `任务：开始 {}，完成 {}，失败 {}，重新规划 {}。选择击杀目标 {}。飞行 {}。切换区域 {}。绕路 {}。打破循环 {}。跳过危险路径点 {}。休息 {}。` |
| `world/WorldBrain.cpp` | 1079 | `Social: {} fights helped, {} resurrections, {} temporary parties formed ({} active), {} ended.` | `社交：助战 {} 次，复活 {} 次，组建临时队伍 {} 次（{} 支进行中），结束 {} 次。` |
| `world/WorldBrain.cpp` | 1084 | `Movement: {} MovePoints issued ({} PathGenerator queries, {} shared no-path cache hits, {} switchbacks, {} Z-rejections), {} redundant skipped, {} stalls ({} repaths, {} detours, {} backtracks, {} gave up), {:.2f} travel retries per task.` | `移动：发出 {} 次 MovePoint（{} 次 PathGenerator 查询，{} 次共享无路径缓存命中，{} 次折返，{} 次 Z 轴拒绝），跳过 {} 次冗余，卡滞 {} 次（重新寻路 {}，绕路 {}，折回 {}，放弃 {}），每个任务平均重试移动 {:.2f} 次。` |
| `world/WorldBrain.cpp` | 1091 | `Reservations: {} exclusive, {} shared, {} conflicts. Heatmap: {} bots in {} cells.` | `预留：独占 {}，共享 {}，冲突 {}。热力图：{} 个机器人分布在 {} 个格子。` |
