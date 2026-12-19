#include "training/TrainingArenaManager.h"
#include "BotAI.h"
#include "BotFactionAlignPolicy.h"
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
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "UnitScript.h"
#include "WorldScript.h"
#include "WorldSession.h"
#include "engine/SpecStrategyRegistry.h"
#include "engine/SpellResolver.h"
#include "engine/CombatUtility.h"
#include "engine/BotRuleset.h"
#include "BotSpawnRandom.h"
#include "BotProgression.h"

// Cross-faction companions. A bot should fight on the side of the real player who grouped it: otherwise the city
// guards of the leader's faction read the bot's own race faction and kill it inside its own group. The alignment is a
// reaction overlay and nothing else -- no race change, no SetFaction, no reputation edit, no database write -- so it
// cannot leak past the group: the bot reverts the moment it leaves, logs out or despairs back into the pool, because
// the next reaction query simply finds no anchor. Unit::GetReactionTo resolves hostility for player-controlled units
// and for the NPC judging them, and it is the single choke point for guards (Creature::CanStartAttack ->
// Unit::IsHostileTo -> Unit::GetReactionTo). Only the NPC side of that pair is answered (see IfNormalReaction); the
// bot's own reading of the guard stays hostile, which is reported rather than papered over. Gated by
// CoaBots.Companion.AlignFactionToLeader.
namespace
{
    bool f_alignFactionToLeader = false; // cached from config, refreshed on startup and on .reload config

    // The player whose side `bot` must be treated as: the group's leader, whenever the leader is of the other faction.
    // In practice the leader is a real player: the module's own GroupScript refuses to create or grow a party that
    // holds no real player (BotMgr.cpp, "a party cannot contain only companions"). The leader's race is the authority
    // here, not GetTeamId(): both come from ChrRaces.TeamID, but the race-based answer cannot be polluted by a
    // battleground team or an earlier SetTeam.
    Player* AlignAnchor(Player* bot)
    {
        Group* group = bot->GetGroup();
        if (!group)
            return nullptr;

        // The leader is the anchor: GetTeamId(true) is the race-based side (ChrRaces.TeamID), so a battleground team
        // assignment or an earlier SetTeam cannot make the wrong player the reference.
        Player* leader = group->GetLeader();
        BotFactionAlignPolicy::AnchorFacts facts;
        facts.hasGroup = true;
        facts.isBattlegroundGroup = group->isBGGroup();
        facts.isBattlefieldGroup = group->isBFGroup();
        facts.hasLeader = leader != nullptr;
        facts.leaderIsSelf = leader == bot;
        facts.leaderTeam = leader ? uint32(leader->GetTeamId(true)) : 0;
        facts.botTeam = uint32(bot->GetTeamId(true));
        return BotFactionAlignPolicy::NeedsAlignment(facts) ? leader : nullptr;
    }

    // The anchor of `unit` when `unit` belongs to a bot that is grouped with a real player of the other faction.
    Player* AlignedBotAnchor(Unit const* unit)
    {
        Player* owner = unit->GetAffectingPlayer();
        if (!owner || !owner->IsInWorld() || !sBotMgr->IsBotPlayer(owner))
            return nullptr;
        return AlignAnchor(owner);
    }
}

class coa_playerbots_worldscript : public WorldScript
{
public:
    coa_playerbots_worldscript() : WorldScript("coa_playerbots_worldscript", { WORLDHOOK_ON_UPDATE, WORLDHOOK_ON_STARTUP, WORLDHOOK_ON_SHUTDOWN, WORLDHOOK_ON_AFTER_CONFIG_LOAD }) { }

    // Cached so the reaction hook below does not hit the config map on every hostility query; refreshed here so the
    // switch can be flipped in a live session (.reload config) to compare both behaviors.
    void OnAfterConfigLoad(bool /*reload*/) override
    {
        f_alignFactionToLeader = sConfigMgr->GetOption<bool>("CoaBots.Companion.AlignFactionToLeader", true);
    }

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
        f_alignFactionToLeader = sConfigMgr->GetOption<bool>("CoaBots.Companion.AlignFactionToLeader", true);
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
        BotAI::NoteNexusDeath(player);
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

// The reaction overlay itself: one query, one answer. Returning false replaces the engine's reaction for that query
// only; nothing is stored on the unit, so the next query (after the bot left the group) goes back to the race faction.
class coa_bot_faction_align_script : public UnitScript
{
public:
    coa_bot_faction_align_script() : UnitScript("coa_bot_faction_align_script", true, { UNITHOOK_IF_NORMAL_REACTION }) { }

    bool IfNormalReaction(Unit const* unit, Unit const* target, ReputationRank& reaction) override
    {
        if (!f_alignFactionToLeader || !unit || !target)
            return true;

        Player* unitOwner = unit->GetAffectingPlayer();
        Player* targetOwner = target->GetAffectingPlayer();
        // Player against player: PvP flags, duels, raid membership and battleground sides keep the engine's answer.
        if (unitOwner && targetOwner)
            return true;

        // NPC judging the bot (this is the guard): answer with the NPC's reaction to the player whose side the bot now
        // fights on. A faction that can hold reputation -- every city guard -- reaches this hook, because for the NPC
        // role the core's player-controlled branch does not apply.
        //
        // The mirrored case, a bot judging an NPC, is deliberately NOT answered here: for a player-controlled unit the
        // core returns IsAtWar-based hostility before this hook (Unit.cpp:8336-8346), and for every other faction type
        // answering with the leader's reaction would downgrade ordinary monsters (neutral to any player) from hostile
        // to neutral. So the bot keeps reading guards as hostile, and whether it may strike first is a bot-side target
        // filter question, not a reaction question.
        if (targetOwner)
        {
            Player* anchor = AlignedBotAnchor(target);
            if (!anchor)
                return true;
            reaction = unit->GetReactionTo(anchor);
            return false;
        }

        return true;
    }
};

// Evidence without a hot-path log: group changes are rare, so the alignment transitions are logged here (and only
// here) -- one line when a companion starts fighting as the leader's faction, one when it goes back to its own.
class coa_bot_faction_align_group_script : public GroupScript
{
public:
    coa_bot_faction_align_group_script() : GroupScript("coa_bot_faction_align_group_script", { GROUPHOOK_ON_ADD_MEMBER, GROUPHOOK_ON_REMOVE_MEMBER, GROUPHOOK_ON_CHANGE_LEADER }) { }

    void OnAddMember(Group* /*group*/, ObjectGuid guid) override { LogAlignment(guid, "join"); }
    void OnRemoveMember(Group* /*group*/, ObjectGuid guid, RemoveMethod /*method*/, ObjectGuid /*kicker*/, char const* /*reason*/) override { LogAlignment(guid, "leave"); }
    void OnChangeLeader(Group* /*group*/, ObjectGuid newLeaderGuid, ObjectGuid /*oldLeaderGuid*/) override { LogAlignment(newLeaderGuid, "leader"); }

private:
    static void LogAlignment(ObjectGuid guid, char const* reason)
    {
        if (!f_alignFactionToLeader)
            return;
        Player* bot = ObjectAccessor::FindPlayer(guid);
        if (!bot || !sBotMgr->IsBotPlayer(bot))
            return;
        Player* anchor = AlignAnchor(bot);
        if (!anchor)
        {
            LOG_DEBUG("module.coa-playerbots", "FactionAlign: '{}' (race {}, team {}) {} -- no cross-faction leader anchor, own faction kept",
                bot->GetName(), uint32(bot->getRace()), uint32(bot->GetTeamId(true)), reason);
            return;
        }
        LOG_INFO("module.coa-playerbots", "FactionAlign: '{}' (race {}, team {}) {} -- now judged as '{}' (team {}) on map {}",
            bot->GetName(), uint32(bot->getRace()), uint32(bot->GetTeamId(true)), reason,
            anchor->GetName(), uint32(anchor->GetTeamId(true)), bot->GetMapId());
    }
};

void AddSC_coa_playerbots_worldscript()
{
    new coa_playerbots_worldscript();
    new coa_playerbots_playerscript();
    new coa_bot_faction_align_script();
    new coa_bot_faction_align_group_script();
}
