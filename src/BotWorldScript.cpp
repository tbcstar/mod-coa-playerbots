#include "training/TrainingArenaManager.h"
#include "BotAI.h"
#include "BotPerformance.h"
#include "BotCheckpoint.h"
#include "BotBenchmarkDriver.h"
#include "BotScheduling.h"
#include "BotWorkBudget.h"
#include "BotMgr.h"
#include "BotScaling.h"
#include "BotTalentBuilds.h"
#include "BotWorldBehavior.h"
#include "WorldBrain.h"
#include "DangerMap.h"
#include "dialogue/BotDialogueManager.h"
#include "world/encounters/WorldEncounterDirector.h"
#include "Config.h"
#include "Creature.h"
#include "KillRewarder.h"
#include "Log.h"
#include "Group.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "WorldScript.h"
#include "WorldSession.h"
#include "engine/SpecStrategyRegistry.h"
#include "engine/SpellResolver.h"
#include "engine/CombatUtility.h"
#include "engine/BotRuleset.h"
#include "BotSpawnRandom.h"
#include "BotProgression.h"

class coa_playerbots_worldscript : public WorldScript
{
public:
    coa_playerbots_worldscript() : WorldScript("coa_playerbots_worldscript", { WORLDHOOK_ON_UPDATE, WORLDHOOK_ON_STARTUP, WORLDHOOK_ON_SHUTDOWN }) { }

    void OnUpdate(uint32 diff) override
    {
        // Server-side stall evidence, off unless CoaBots.Perf.TickGapLogMs is positive: one line per world
        // tick that waited longer than the threshold. This is what lets a lag report be confirmed or
        // rejected from the server side without rebuilding; it is not a performance histogram (see Perf.*).
        if (uint32 const tickGapLogMs = sConfigMgr->GetOption<uint32>("CoaBots.Perf.TickGapLogMs", 0); tickGapLogMs && diff > tickGapLogMs)
            LOG_INFO("module.coa-playerbots", "WorldTickGap {} ms (online bots {})",
                diff, sBotMgr->GetOnlineBots().size());

        CoaBotScheduling::BeginBudgetFrame();
        CoaBotPerf::Tick();
        CoaTraining::Update(diff);
        sBotMgr->Update(diff);
        CoaBotBenchmark::Update(diff);
    }

    // Called by the world server's main function as soon as the world loop has ended, while the databases are still
    // open and the maps still exist: the one moment every companion can be saved and taken out of the world. (The
    // core also has a "log the bots out" call in its kick-all-players pass, but that one is compiled in only for the
    // upstream playerbots module, which brings a database of its own that this server does not use.)
    void OnShutdown() override
    {
        CoaTraining::Shutdown();
        if (sBotMgr->BotsEnabled())
        {
            WorldEncounterDirector::ResetAll();
            CoaBotPerf::WriteCheckpoint();
            sBotMgr->LogoutAllBots();
        }
        CoaBotPerf::Shutdown();
    }

    // User-requested standing behavior: every known bot character logs itself back in on
    // worldserver startup instead of needing a manual `.botcmd spawnbot`/`spawnrandom`/
    // `spawnleveled` after every restart. Gated behind CoaBots.AutoLoginOnStartup so a
    // dev/test session can still boot clean (no bots) when that's what's actually wanted.
    void OnStartup() override
    {
        CoaBotPerf::Configure();
        BotAI::SpellResolver::SetRankLookupOptimization(sConfigMgr->GetOption<bool>("CoaBots.Spells.OptimizeRankLookup", false));
        BotAI::CombatUtility::SetLazyCleanseScan(sConfigMgr->GetOption<bool>("CoaBots.Spells.LazyCleanseScan", false));
        BotAI::SpellResolver::SetLearnedRankCache(sConfigMgr->GetOption<bool>("CoaBots.Spells.CacheLearnedRanks", false));
        BotAI::SpellResolver::SetPreferRebornTwins(sConfigMgr->GetOption<bool>("CoaBots.Spells.PreferRebornTwins", true) &&
            BotAI::GetServerRuleset() == BotAI::BotRuleset::Reborn);
        CoaBotScheduling::Configure();
        CoaBotScheduling::ConfigureBudgets();
        CoaBotBenchmark::Configure();
        CoaTraining::Initialize();
        if (!sBotMgr->BotsEnabled())
            return;

        BotTalentBuilds::Initialize();
        BotAI::SpecStrategyRegistry::Validate();
        sBotMgr->LoadGuildGatherOrders();
        BotAI::LoadGatherLootData();
        BotWorldBehavior::LoadConfig();
        // Quest knowledge base, objective handlers' config: built once, after the world loaded.
        WorldBrain::Initialize();
        DangerMap::Initialize();
        sBotDialogueMgr.Initialize(sConfigMgr->GetOption<std::string>("CoaBots.Dialogue.DataDir", ""));
        WorldEncounterDirector::LoadConfig();

        // Single startup entry point (CoaBots.AutoLoginOnStartup): an empty registry is seeded
        // first through the gradual spawnrandom queue, then every registered bot character is
        // queued for auto-login. See BotMgr::StartupAutoLogin.
        // On-demand mode (CoaBots.Adaptive.TargetOnline = 0) raises nothing here: companions only
        // log in after a real player waits in LFG/BG, then idle ones are recycled again.
        if (sBotMgr->LazyOnDemandMode())
        {
            LOG_INFO("module.coa-playerbots.lazy",
                "BotLazy: on-demand population -- no companions are raised at startup (LFG wait {}s, battleground wait {}s).",
                sConfigMgr->GetOption<uint32>("CoaBots.Lazy.LfgWaitSeconds", 180),
                sConfigMgr->GetOption<uint32>("CoaBots.Lazy.BgWaitSeconds", 60));
        }
        else if (sConfigMgr->GetOption<bool>("CoaBots.AutoLoginOnStartup", false))
            sBotMgr->StartupAutoLogin();
    }
};

class coa_playerbots_playerscript : public PlayerScript
{
public:
    coa_playerbots_playerscript() : PlayerScript("coa_playerbots_playerscript", { PLAYERHOOK_ON_REWARD_KILL_REWARDER, PLAYERHOOK_ON_LOGOUT, PLAYERHOOK_ON_PLAYER_KILLED_BY_CREATURE, PLAYERHOOK_ON_PLAYER_JUST_DIED, PLAYERHOOK_ON_LOOT_ITEM, PLAYERHOOK_ON_LEARN_SPELL, PLAYERHOOK_ON_LEVEL_CHANGED }) { }

    void OnPlayerLootItem(Player* player, Item*, uint32 count, ObjectGuid lootGuid) override
    {
        if (player && player->GetSession() && player->GetSession()->IsBot())
        {
            CoaBotScheduling::Notify(player->GetGUID(), true);
            CoaBotPerf::Increment(lootGuid.IsGameObject() ? "gathered_items" : "looted_items", count);
        }
    }

    void OnPlayerLearnSpell(Player* player, uint32) override
    {
        if (player && player->GetSession() && player->GetSession()->IsBot())
            CoaBotScheduling::Notify(player->GetGUID(), true);
    }

    void OnPlayerLevelChanged(Player* player, uint8) override
    {
        if (!player || !player->GetSession() || !player->GetSession()->IsBot())
            return;
        CoaBotScheduling::Notify(player->GetGUID(), true);
        if (!sBotMgr->BotsEnabled())
            return;
        BotAI::BotRuleset const ruleset = BotAI::GetBotRuleset(player);
        if (ruleset == BotAI::BotRuleset::Wildcard)
            BotSpawn::ApplyWildcardBotSetup(player, player->GetLevel());
        else if (ruleset == BotAI::BotRuleset::Reborn)
            BotSpawn::ApplyRebornBotSetup(player, player->GetLevel());
    }

    void OnPlayerLogout(Player* player) override
    {
        if (!sBotMgr->BotsEnabled() || !player)
            return;
        WorldEncounterDirector::OnPlayerLogout(player->GetGUID());
    }

    // One line per bot death, so what kills the open-world bots can be counted instead of guessed: the killer, its level
    // against the bot's, how many creatures were on the bot, where. Runs on a map thread and only reads and logs.
    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        if (!killer || !killed || !BotMgr::IsBotAccountId(killed->GetSession()->GetAccountId()))
            return;

        CreatureTemplate const* cinfo = killer->GetCreatureTemplate();
        Group const* group = killed->GetGroup();
        LOG_INFO("module.coa-playerbots", "BotDeath: '{}' (class {}, level {}, {} max hp) killed by '{}' (entry {}, level {}, rank {}, {} attackers) on map {} zone {} at ({:.0f} {:.0f} {:.0f}), group of {}, in combat {}. Last hits: {}",
            killed->GetName(), uint32(killed->getClass()), uint32(killed->GetLevel()), killed->GetMaxHealth(), killer->GetName(), killer->GetEntry(),
            uint32(killer->GetLevel()), cinfo ? uint32(cinfo->rank) : 0u, killed->getAttackers().size(), killed->GetMapId(), killed->GetZoneId(),
            killed->GetPositionX(), killed->GetPositionY(), killed->GetPositionZ(), group ? group->GetMembersCount() : 1u, killed->IsInCombat(), BotScaling::RecentHits(killed->GetGUID()));
    }

    void OnPlayerJustDied(Player* player) override
    {
        if (!player || !BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;

        CoaBotPerf::Increment("bot_deaths");
        DangerMap::NoteDeath(player->GetMapId(), player->GetPositionX(), player->GetPositionY());
        LOG_INFO("module.coa-playerbots", "BotDeath: '{}' (class {}, level {}) died on map {} zone {} at ({:.0f} {:.0f} {:.0f}), underwater {}, attackers {}, in combat {}.",
            player->GetName(), uint32(player->getClass()), uint32(player->GetLevel()), player->GetMapId(), player->GetZoneId(),
            player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), player->IsUnderWater(), player->getAttackers().size(), player->IsInCombat());
    }

    void OnPlayerRewardKillRewarder(Player* player, KillRewarder* rewarder, bool /*isDungeon*/, float& /*rate*/) override
    {
        if (!sBotMgr->BotsEnabled() || !player || !rewarder)
            return;

        if (player->GetSession() && player->GetSession()->IsBot()) CoaBotPerf::Increment("bot_kills");
        Unit* victim = rewarder->GetVictim();
        if (!victim)
            return;

        if (Player* victimPlayer = victim->ToPlayer())
        {
            BotMgr::KillEvent pvpEvent;
            pvpEvent.killer = player->GetGUID();
            pvpEvent.victim = victimPlayer->GetGUID();
            sBotMgr->PostKillEvent(pvpEvent);
            return;
        }

        Creature* creature = victim->ToCreature();
        if (!creature)
            return;

        // This hook runs on a map thread. Only read what belongs to this creature's own map here and
        // hand the rest to the world thread through the bot manager's locked queue.
        BotMgr::KillEvent event;
        event.killer = player->GetGUID();
        event.victim = creature->GetGUID();

        // In auto-dungeon mode, if this creature was a dungeon boss, record it as cleared
        if (creature->GetMap() && (creature->GetMap()->IsDungeon() || creature->GetMap()->IsRaid()))
        {
            if (CreatureTemplate const* cinfo = creature->GetCreatureTemplate())
            {
                if (cinfo->HasFlagsExtra(CREATURE_FLAG_EXTRA_DUNGEON_BOSS) || cinfo->rank == CREATURE_ELITE_WORLDBOSS)
                {
                    Group* group = player->GetGroup();
                    event.bossLeader = group ? group->GetLeaderGUID() : player->GetGUID();
                    event.bossEntry = cinfo->Entry;
                }
            }
        }

        sBotMgr->PostKillEvent(event);
    }
};

void AddSC_coa_playerbots_worldscript()
{
    new coa_playerbots_worldscript();
    new coa_playerbots_playerscript();
}
