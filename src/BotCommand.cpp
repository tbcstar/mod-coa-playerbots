#include "training/TrainingArenaManager.h"
#include "BotStrings.h"
#include "BotGear.h"
#include "BotAI.h"
#include "BotPerformance.h"
#include "BotMovement.h"
#include "BotBattlegroundFill.h"
#include "BotClassPool.h"
#include "BotEconomy.h"
#include "BotFormations.h"
#include "BotLfgFill.h"
#include "BotMgr.h"
#include "WorldBrain.h"
#include "DangerMap.h"
#include "StringFormat.h"
#include "world/encounters/WorldEncounterDirector.h"
#include "dialogue/BotDialogueManager.h"
#include "dialogue/EncounterPresentation.h"
#include "BotSpawnRandom.h"
#include "engine/CombatUtility.h"
#include "dungeon/DungeonEventRegistry.h"
#include "dungeon/DungeonRoster.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "BotTalentBuilds.h"
#include "BotRoleRoster.h"
#include "BotRoleSwitch.h"
#include "ClassSpecRoles.h"
#include "DatabaseEnv.h"
#include <algorithm>
#include <cctype>
#include <map>
#include "Chat.h"
#include "CellImpl.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Creature.h"
#include "InstanceScript.h"
#include "Map.h"
#include "CommandScript.h"
#include "GameTime.h"
#include "LFGMgr.h"
#include "ObjectAccessor.h"
#include "ObjectGuid.h"
#include "PathGenerator.h"
#include "Player.h"
#include "RBAC.h"
#include "ScriptMgr.h"
#include <list>
#include <sstream>
#include <string>
#include <vector>

using namespace CoaDungeon;  // the scripted dungeon code, kept apart from mod-dungeon-clear

using namespace Acore::ChatCommands;

// A companion that appears or vanishes is otherwise untraceable: a GM chat command is never
// written to Server.log, so record the requester next to the change itself.
static void LogBotAdminRequest(ChatHandler* handler, char const* action, ObjectGuid::LowType charLowGuid)
{
    auto* session = handler ? handler->GetSession() : nullptr;
    Player* issuer = session ? session->GetPlayer() : nullptr;
    LOG_INFO("module.coa-playerbots", "BotMgr: '.bot {} {}' requested by {} (account {}).", action,
        charLowGuid, issuer ? issuer->GetName() : "console", session ? session->GetAccountId() : 0);
}

class botcmd_commandscript : public CommandScript
{
public:
    botcmd_commandscript() : CommandScript("botcmd_commandscript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable botcmdCommandTable =
        {
            { "spawnbot",     HandleBotSpawnCommand,        rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawnrandom",  HandleBotSpawnRandomCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawnleveled", HandleBotSpawnLeveledCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawnfleet",   HandleBotSpawnFleetCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawncustom",  HandleBotSpawnCustomCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "acceptinvite",      HandleBotAcceptInviteCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "acceptguildinvite", HandleBotAcceptGuildInviteCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "invite",            HandleBotInviteCommand,            rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildinvite",       HandleBotGuildInviteCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildcreate",       HandleBotGuildCreateCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildgather",       HandleBotGuildGatherCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guilddeposit",      HandleBotGuildDepositCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildwithdraw",     HandleBotGuildWithdrawCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guilddepositgold",  HandleBotGuildDepositGoldCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildwithdrawgold", HandleBotGuildWithdrawGoldCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "despawn",      HandleBotDespawnCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "despawnall",   HandleBotDespawnAllCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "loginall",     HandleBotLoginAllCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "adoptbots",    HandleBotAdoptBotsCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawncancel",  HandleBotSpawnCancelCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "purgeall",     HandleBotPurgeAllCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "purgecustomraces", HandleBotPurgeCustomRacesCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "listauras",    HandleBotListAurasCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "runchat",      HandleBotRunChatCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "hasspells",    HandleBotHasSpellsCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "attack",       HandleBotAttackCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "setrole",      HandleBotSetRoleCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "checkrole",    HandleBotCheckRoleCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "profile",      HandleBotProfileCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "abilities",    HandleBotAbilitiesCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "resources",    HandleBotResourcesCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "strategy",     HandleBotStrategyCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "brain",        HandleBotBrainCommand,        rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "perf", HandleBotPerfCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "worldstats",   HandleBotWorldStatsCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "encounter",    HandleBotEncounterCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "dialogue",     HandleBotDialogueCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "learnspec",    HandleBotLearnSpecCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
    { "roles",         HandleBotRolesCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
    { "rolesrebalance", HandleBotRolesRebalanceCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
{ "purgeexcluded",  HandleBotPurgeExcludedCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
    { "roleswitch",    HandleBotRolesSwitchCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "itemfit",      HandleBotItemFitCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "follow",       HandleBotFollowCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "stay",         HandleBotStayCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "stopattack",   HandleBotStopAttackCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "kill",         HandleBotKillCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "suspend",      HandleBotSuspendCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "resume",       HandleBotResumeCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "joinbg",       HandleBotJoinBGCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "joinlfg",      HandleBotJoinLfgCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "manaspells",   HandleBotManaSpellsCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "roster",       HandleBotRosterCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "quickfill",    HandleBotQuickFillCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "invitebot",    HandleBotInviteRoleCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "botlist",      HandleBotListCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "craftorder",   HandleBotCraftOrderCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "recipecoverage", HandleBotRecipeCoverageCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildroster",  HandleBotGuildRosterCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "formation",    HandleBotFormationCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "geartrainer",  HandleBotGearTrainerCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "freshen",      HandleBotFreshenCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "revive",       HandleBotReviveCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "professiontrainer", HandleBotProfessionTrainerCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "economy",      HandleBotEconomyCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "movement",     HandleBotMovementCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "pathtest",     HandleBotPathTestCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "dangertest",   HandleBotDangerTestCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "dangernote",   HandleBotDangerNoteCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "talenttest",   HandleBotTalentTestCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "train", HandleTrainingCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "autodungeon",  HandleBotAutoDungeonCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes }
        };

        static ChatCommandTable commandTable =
        {
            { "botcmd", botcmdCommandTable },
            { "fixbotgear", HandleFixBotGear, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes }
        };

        return commandTable;
    }

    static bool HandleBotPerfCommand(ChatHandler* handler, Tail args)
    {
        std::string action(args);
        if (action == "reset") CoaBotPerf::Reset();
        else if (action == "dump")
            handler->SendSysMessage(CoaBotPerf::RequestDump() ? BotStrings::Tr("CoaBotPerf 报告已排入队列") : BotStrings::Tr("CoaBotPerf 已禁用或报告仍在生成"));
        else if (!action.empty() && action != "status") return false;
        handler->SendSysMessage(CoaBotPerf::Status());
        return true;
    }

    static bool HandleTrainingCommand(ChatHandler* handler, Tail args)
    {
        CoaTraining::Command(handler, std::string(args));
        return true;
    }

    static bool HandleFixBotGear(ChatHandler* handler, Tail args)
    {
        BotGear::Command(handler, std::string(args));
        return true;
    }

    // What bots would sell and why (plan only): see BotEconomy.h.
    static bool HandleBotEconomyCommand(ChatHandler* handler, Tail args)
    {
        BotEconomy::HandleCommand(handler, std::string(args));
        return true;
    }

    // On-demand population: manual raise/create commands are only a debug escape hatch. A
    // deployment may forbid them entirely (CoaBots.Lazy.AllowManualSpawn = 0) so that companions
    // only ever appear from a real player's LFG/BG wait, never from an operator shortcut.
    static bool RejectManualSpawnInOnDemand(ChatHandler* handler, char const* command)
    {
        if (!sBotMgr->LazyOnDemandMode())
            return false;
        if (sConfigMgr->GetOption<bool>("CoaBots.Lazy.AllowManualSpawn", true))
            return false;

        LOG_INFO("module.coa-playerbots.lazy", "BotLazy: refusing '.botcmd {}' in on-demand mode (CoaBots.Lazy.AllowManualSpawn = 0).", command);
        if (handler)
            handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are raised on demand here; manual spawning is disabled (CoaBots.Lazy.AllowManualSpawn = 0)."));
        return true;
    }

    static bool HandleBotSpawnCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        if (RejectManualSpawnInOnDemand(handler, "spawnbot"))
            return true;
        LogBotAdminRequest(handler, "spawnbot", charLowGuid);
        sBotMgr->SpawnBot(charLowGuid, handler);
        return true;
    }

    // One-time migration for servers that ran the old prefix-only account policy. Dry run by
    // default; '.botcmd adoptbots confirm' registers the module's own legacy accounts so they
    // can be spawned again under the registered-account boundary. Accounts that are not
    // "<prefix><digits>" (a real player who merely shares the prefix) are never adopted.
    static bool HandleBotAdoptBotsCommand(ChatHandler* handler, Tail args)
    {
        sBotMgr->AdoptLegacyBotAccounts(handler, std::string(args) == "confirm");
        return true;
    }

    // Creates brand new bot characters on the fly (see BotSpawnRandom.cpp), instead of only
    // being able to spawn existing hand-made test characters. Omit count to use the
    // configured CoaBots.RandomSpawn.DefaultCount; always clamped to
    // CoaBots.RandomSpawn.MaxCount regardless of what's asked for.
    static bool HandleBotSpawnRandomCommand(ChatHandler* handler, Optional<uint32> count)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        if (RejectManualSpawnInOnDemand(handler, "spawnrandom"))
            return true;
        BotSpawn::SpawnRandomBots(count.value_or(0), handler);
        return true;
    }

    // Population batch: random levels (mostly 1-10), professions, bags, food/water, and
    // level-bracketed gear -- see BotSpawnRandom.h/.cpp's SpawnLeveledBots.
    static bool HandleBotSpawnLeveledCommand(ChatHandler* handler, uint32 count)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        if (RejectManualSpawnInOnDemand(handler, "spawnleveled"))
            return true;
        BotSpawn::SpawnLeveledBots(count, handler);
        return true;
    }

    // Debugging population: one bot per custom class (21 total), same race and level, logged in
    // synchronously -- see BotSpawnRandom.h/.cpp's SpawnClassFleet. `.botcmd spawnfleet 1 1` for
    // 21 Human level-1 bots.
    static bool HandleBotSpawnFleetCommand(ChatHandler* handler, uint8 race, uint8 level)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        if (RejectManualSpawnInOnDemand(handler, "spawnfleet"))
            return true;
        BotSpawn::SpawnClassFleet(race, level, handler);
        return true;
    }

    static bool HandleBotSpawnCustomCommand(ChatHandler* handler, uint32 count, uint8 level, Optional<uint8> classId, Optional<uint32> specId, Optional<std::string> archetypeId)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        if (RejectManualSpawnInOnDemand(handler, "spawncustom"))
            return true;
        BotSpawn::SpawnCustomBots(count, level, classId.value_or(0), specId.value_or(0), archetypeId.value_or(""), handler);
        return true;
    }

    // Debug/testing entry point: makes an online bot solo-join a real Battleground queue
    // (see BotBattlegroundFill.h) -- there's no other way to exercise that path or the
    // BotBattlegroundFill auto-fill hook it triggers without a real client driving a
    // battlemaster NPC's gossip menu.
    static bool HandleBotJoinBGCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 bgTypeId)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        BotBGFill::JoinBotToBattlegroundQueue(bot, bgTypeId, handler);
        return true;
    }

    // The dungeon roster the bot's group works through on its map: bosses and objectives in clear order, what is done, the events of the map.
    static bool HandleBotRosterCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot || !bot->GetMap())
        {
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        Map* map = bot->GetMap();
        handler->PSendSysMessage(BotStrings::Tr("ROSTER map {} difficulty {}: {}"), map->GetId(), uint32(map->GetDifficulty()), DungeonRoster::Describe(map, bot));
        std::string events;
        for (DungeonEvent const& ev : DungeonEventRegistry::AllEvents())
            if (ev.mapId == map->GetId())
                events += Acore::StringFormat("[{} #{} {} steps{}] ", ev.name, ev.id, ev.steps.size(), ev.activation == EventActivation::Conditional ? " cond" : "");
        handler->PSendSysMessage(BotStrings::Tr("EVENTS: {}"), events.empty() ? "无" : events);
        // What the map's script and the surroundings look like right now: the first thing to read when a group stands still.
        if (InstanceMap* instanceMap = map->ToInstanceMap())
            if (InstanceScript* inst = instanceMap->GetInstanceScript())
            {
                std::string states, data;
                for (uint32 i = 0; i < 12; ++i)
                    states += Acore::StringFormat("{}:{} ", i, uint32(inst->GetBossState(i)));
                for (uint32 i = 0; i < 64; ++i)
                    if (uint32 v = inst->GetData(i))
                        data += Acore::StringFormat("{}={} ", i, v);
                handler->PSendSysMessage(BotStrings::Tr("STATE bosses {}| data {}"), states, data.empty() ? "无" : data);
            }
        std::list<Unit*> units;
        {
            Acore::AnyUnitInObjectRangeCheck check(bot, 70.0f);
            Acore::UnitListSearcher<Acore::AnyUnitInObjectRangeCheck> searcher(bot, units, check);
            Cell::VisitObjects(bot, searcher, 70.0f);
        }
        std::list<Creature*> around;
        for (Unit* u : units)
            if (Creature* creature = u->ToCreature())
                around.push_back(creature);
        around.sort([&](Creature* a, Creature* b) { return bot->GetExactDist(a) < bot->GetExactDist(b); });
        std::string census;
        uint32 shown = 0;
        for (Creature* c : around)
        {
            if (!c || shown >= 22)
                break;
            census += Acore::StringFormat("[{} {} {:.0f}yd{}{} f{:x} h{}] ", c->GetEntry(), c->GetName(), bot->GetExactDist(c), c->IsAlive() ? "" : " dead",
                c->IsInCombat() ? " cmb" : "", c->GetUInt32Value(UNIT_FIELD_FLAGS), c->IsHostileTo(bot) ? 1 : 0);
            ++shown;
        }
        handler->PSendSysMessage(BotStrings::Tr("NEAR {}"), census.empty() ? "无" : census);
        return true;
    }

    // Lists the spells of an online bot that the combat layer treats as mana restoration.
    static bool HandleBotManaSpellsCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        std::string line;
        for (uint32 id : BotAI::CombatUtility::ListManaRestoreSpells(bot))
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            line += Acore::StringFormat(" {}({})", id, info ? info->SpellName[0] : "?");
        }
        handler->PSendSysMessage(BotStrings::Tr("MANASPELLS class {} power {}: {}"), uint32(bot->getClass()), uint32(bot->getPowerType()), line.empty() ? " 无" : line);
        return true;
    }

    // Debug/testing entry point: makes an online bot solo-join the real Dungeon Finder queue
    // (LFGMgr::JoinLfg -- the exact same call HandleLfgJoinOpcode itself makes for a real
    // client), which naturally triggers BotLfgFill's auto-fill hook (PLAYERHOOK_CAN_JOIN_LFG
    // fires from inside JoinLfg itself) the same way a real player's own queue click would.
    // roleBit: 2=Tank, 4=Healer, 8=Damage (lfg::PLAYER_ROLE_*).
    static bool HandleBotJoinLfgCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid,
        uint32 dungeonId, uint8 roleBit)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        lfg::LfgDungeonSet dungeons;
        dungeons.insert(dungeonId);
        lfg::LfgLockMap const locks = sLFGMgr->GetLockedDungeons(bot->GetGUID());
        auto lockItr = locks.find(dungeonId);
        lfg::LfgQueuePolicy policy;
        sScriptMgr->OnResolveLfgQueuePolicy(bot->GetGUID(), policy);
        sLFGMgr->JoinLfg(bot, roleBit, dungeons, "");
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: lfg state before {} after {}; lock status of dungeon {}: {}; queue mode {}; deserter aura {}; in group {}; options {}."),
                0, uint32(sLFGMgr->GetState(bot->GetGUID())), dungeonId, lockItr == locks.end() ? -1 : int32(lockItr->second), uint32(policy.compositionMode),
                bot->HasAura(lfg::LFG_SPELL_DUNGEON_DESERTER), bot->GetGroup() != nullptr, uint32(sLFGMgr->GetOptions()));
        BotLfgFill::WatchForProposal(bot);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' asked to join LFG for dungeon {} as role {}."),
                bot->GetName(), dungeonId, roleBit);
        return true;
    }

    static bool HandleBotAcceptInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        sBotMgr->AcceptInvite(charLowGuid, handler);
        return true;
    }

    // Debug/testing entry point for BotMgr::QuickFillGroup -- charLowGuid here is the
    // *commanding* player (real character or bot, resolved the same way ListAuras/HasSpells
    // resolve "any online player by low guid"), not a bot to act on.
    static bool HandleBotQuickFillCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), charLowGuid);
            return true;
        }
        sBotMgr->QuickFillGroup(commander, handler);
        return true;
    }

    // `.botcmd botlist <player guid> [page] [role]`: what the addon's Browse tab would receive.
    static bool HandleBotListCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Optional<uint32> page, Optional<std::string> role)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), charLowGuid);
            return true;
        }
        BotMgr::BotListQuery query;
        query.page = page.value_or(0);
        if (role && *role == "tank")
            query.role = int32(BotRole::Tank);
        else if (role && *role == "healer")
            query.role = int32(BotRole::Healer);
        else if (role && *role == "dps")
            query.role = int32(BotRole::Dps);
        for (std::string const& line : sBotMgr->GetBotList(commander, query))
            handler->SendSysMessage(line);
        return true;
    }

    // `.botcmd invitebot <player guid> <tank|healer|dps>`: what the addon's "Invite" button does for that player.
    static bool HandleBotInviteRoleCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string role)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), charLowGuid);
            return true;
        }
        BotRole parsed = BotRole::Dps;
        if (role == "tank")
            parsed = BotRole::Tank;
        else if (role == "healer")
            parsed = BotRole::Healer;
        else if (role != "dps")
        {
            handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd invitebot <player guid> <tank|healer|dps>"));
            return true;
        }
        sBotMgr->InviteBotForRole(commander, parsed, handler);
        return true;
    }

    // One-off bootstrap: tops up empty gear slots on one online bot (charLowGuid given) or
    // every currently online bot (omitted) with a modest ilvl-200 baseline -- see
    // BotMgr::GearUpBot for why (freshly spawnrandom'd bots start with almost no gear and
    // fail dungeon average-item-level gates like Halls of Stone heroic's 180).

    // Lets a dead bot give up its corpse even though it is grouped with a real player: the party
    // hold (CoaBots.Death.ReleaseTimeoutSec) otherwise keeps it lying there until somebody resurrects it.
    static bool HandleBotReviveCommand(ChatHandler* handler, Optional<ObjectGuid::LowType> charLowGuid)
    {
        if (!charLowGuid)
        {
            handler->SendSysMessage(BotStrings::Tr("Bot revive: usage -- .botcmd revive <charLowGuid>."));
            return true;
        }

        Player* bot = sBotMgr->FindBotPlayer(*charLowGuid);
        if (!bot)
        {
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), *charLowGuid);
            return true;
        }

        if (bot->IsAlive())
        {
            handler->SendSysMessage(BotStrings::Tr("Bot revive: this bot is alive."));
            return true;
        }

        BotAI::RequestExplicitCorpseRelease(bot->GetGUID());
        handler->PSendSysMessage(BotStrings::Tr("Bot revive: '{}' will release its spirit on the next tick."), bot->GetName());
        return true;
    }

    static bool HandleBotGearTrainerCommand(ChatHandler* handler, Optional<ObjectGuid::LowType> charLowGuid)
    {
        if (charLowGuid)
        {
            Player* bot = sBotMgr->FindBotPlayer(*charLowGuid);
            if (!bot)
            {
                if (handler)
                    handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), *charLowGuid);
                return true;
            }
            if (bot->IsInCombat() || bot->GetTradeData() || bot->IsBeingTeleported())
            {
                handler->SendSysMessage(BotStrings::Tr("Bot gear: this bot is busy; try again when idle."));
                return true;
            }
            sBotMgr->GearUpBot(bot, handler);
            return true;
        }

        BotGear::Command(handler, "");
        return true;
    }

    // Rebuilds one roster slot in place: logs an offline bot in (SpawnBot) and re-runs the
    // login-time fresh-bot setup, so level, spellbook, talent build, tier-one gear and
    // professions all come from the normal spawn path. Idempotent: running it twice leaves the
    // character in the same state. Level 0 (or omitted) keeps the current level.
    static bool HandleBotFreshenCommand(ChatHandler* handler, Optional<ObjectGuid::LowType> charLowGuid, Optional<uint32> level)
    {
        if (!charLowGuid || !*charLowGuid)
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd freshen <charLowGuid> [level]"));
            return true;
        }

        uint8 targetLevel = uint8(std::min<uint32>(level && *level ? *level : 60u, sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL)));

        Player* online = sBotMgr->FindBotPlayer(*charLowGuid);
        if (online && BotSpawn::IsClassExcluded(online->getClass()))
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: refusing to freshen '{}' -- class {} is excluded from the companion pool."),
                    online->GetName(), uint32(online->getClass()));
            return true;
        }
        if (online)
        {
            BotSpawn::FreshenBot(online, targetLevel);
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: freshened online bot '{}'."), online->GetName());
            return true;
        }

        sBotMgr->SpawnBot(*charLowGuid, handler, [targetLevel](Player* bot)
        {
            BotSpawn::FreshenBot(bot, targetLevel);
        });
        return true;
    }

    // Same one-off-bootstrap shape as geartrainer, but for professions -- backfills this
    // project's original hand-made test characters (and anything else that predates
    // ApplyFreshBotSetup), which have zero profession skills since they never went through it.
    static bool HandleBotProfessionTrainerCommand(ChatHandler* handler, Optional<ObjectGuid::LowType> charLowGuid)
    {
        if (charLowGuid)
        {
            Player* bot = sBotMgr->FindBotPlayer(*charLowGuid);
            if (!bot)
            {
                if (handler)
                    handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), *charLowGuid);
                return true;
            }
            BotSpawn::GrantAllProfessions(bot, bot->GetLevel());
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: granted all professions to '{}'."), bot->GetName());
            return true;
        }

        std::vector<Player*> bots = sBotMgr->GetOnlineBots();
        for (Player* bot : bots)
            BotSpawn::GrantAllProfessions(bot, bot->GetLevel());
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: profession-trainer pass done for {} online bot(s)."), uint32(bots.size()));
        return true;
    }

    // Debug/testing entry point for BotMgr::CraftOrder -- charLowGuid is the requester (any
    // online player, bot or real), same resolution style as quickfill above.
    static bool HandleBotCraftOrderCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid,
        uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->CraftOrder(charLowGuid, itemEntry, count.value_or(1), handler);
        return true;
    }

    // Debug/testing entry point for BotMgr::DumpRecipeCoverage -- see its own header comment
    // for why this exists (the realm's spell_dbc SQL export can't be trusted to answer "does any
    // bot actually know a real crafting recipe").
    static bool HandleBotRecipeCoverageCommand(ChatHandler* handler)
    {
        sBotMgr->DumpRecipeCoverage(handler);
        return true;
    }

    // Debug/testing entry point for BotMgr::GetGuildRosterInfo -- prints what the addon's
    // GUILDROSTER query would receive, without needing a real client round-trip.
    static bool HandleBotGuildRosterCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), charLowGuid);
            return true;
        }
        std::vector<std::string> lines = sBotMgr->GetGuildRosterInfo(commander);
        if (handler)
        {
            if (lines.empty())
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online guild-mate bots found for '{}'."), commander->GetName());
            for (std::string const& line : lines)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: {}"), line);
        }
        return true;
    }

    static bool HandleBotAcceptGuildInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->AcceptGuildInvite(charLowGuid, handler);
        return true;
    }

    static bool HandleBotInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string targetName)
    {
        sBotMgr->Invite(charLowGuid, targetName, handler);
        return true;
    }

    static bool HandleBotGuildInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string targetName)
    {
        sBotMgr->GuildInvite(charLowGuid, targetName, handler);
        return true;
    }

    static bool HandleBotGuildCreateCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string guildName)
    {
        sBotMgr->GuildCreate(charLowGuid, guildName, handler);
        return true;
    }

    static bool HandleBotGuildGatherCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->GuildGather(charLowGuid, itemEntry, count.value_or(1), handler);
        return true;
    }

    static bool HandleBotGuildDepositCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->GuildDepositItem(charLowGuid, itemEntry, count.value_or(0), handler);
        return true;
    }

    static bool HandleBotGuildWithdrawCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->GuildWithdrawItem(charLowGuid, itemEntry, count.value_or(1), handler);
        return true;
    }

    static bool HandleBotGuildDepositGoldCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 copper)
    {
        sBotMgr->GuildDepositMoney(charLowGuid, copper, handler);
        return true;
    }

    static bool HandleBotGuildWithdrawGoldCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 copper)
    {
        sBotMgr->GuildWithdrawMoney(charLowGuid, copper, handler);
        return true;
    }

    // Logs every online bot out; nothing is deleted (see BotMgr::DespawnAllBots).
    static bool HandleBotDespawnAllCommand(ChatHandler* handler)
    {
        uint32 n = sBotMgr->DespawnAllBots();
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: {} bot(s) logged out; no bot character was deleted."), n);
        return true;
    }

    // Queues all offline bots to log in gradually (see BotMgr::QueueAllBotsForAutoLogin).
    static bool HandleBotLoginAllCommand(ChatHandler* handler, Optional<uint32> count)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
            return true;
        }
        uint32 queued = sBotMgr->QueueAllBotsForAutoLogin(count.value_or(0));
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: queued {} offline bot(s) for login."), queued);
        return true;
    }

    // Stops queued spawns; bots that already exist are left alone (see BotSpawn::CancelPendingSpawns).
    static bool HandleBotSpawnCancelCommand(ChatHandler* handler)
    {
        uint32 n = BotSpawn::CancelPendingSpawns();
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: cancelled {} queued bot spawn(s)."), n);
        return true;
    }

    static bool HandleBotDespawnCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        LogBotAdminRequest(handler, "despawn", charLowGuid);
        sBotMgr->DespawnBot(charLowGuid, handler);
        return true;
    }

    // Despawns every online bot and permanently deletes every bot character (see
    // BotMgr::PurgeAllBots) -- for clearing out an old population (e.g. one spawned before the
    // spawnrandom gear-up fix) before respawning a fresh one. Does not create replacement bots
    // itself; follow up with spawnrandom/spawnleveled.
    static bool HandleBotPurgeAllCommand(ChatHandler* handler)
    {
        sBotMgr->PurgeAllBots(handler);
        return true;
    }

    static bool HandleBotPurgeCustomRacesCommand(ChatHandler* handler)
    {
        sBotMgr->PurgeCustomRaceBots(handler);
        return true;
    }

    static bool HandleBotListAurasCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->ListAuras(charLowGuid, handler);
        return true;
    }

    static bool HandleBotRunChatCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Tail command)
    {
        sBotMgr->RunChatCommand(charLowGuid, std::string(command), handler);
        return true;
    }

    static bool HandleBotHasSpellsCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Tail spellIdList)
    {
        std::vector<uint32> spellIds;
        std::string text(spellIdList);
        std::istringstream stream(text);
        uint32 spellId;
        while (stream >> spellId)
            spellIds.push_back(spellId);

        sBotMgr->HasSpells(charLowGuid, spellIds, handler);
        return true;
    }

    static bool HandleBotAttackCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Optional<float> range)
    {
        sBotMgr->AttackNearestHostile(charLowGuid, range.value_or(0.0f), handler);
        return true;
    }

    static bool HandleBotSetRoleCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string roleName)
    {
        sBotMgr->SetRole(charLowGuid, roleName, handler);
        return true;
    }

    static bool HandleBotCheckRoleCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->CheckRole(charLowGuid, handler);
        return true;
    }

    // What the open-world layer is doing with this bot and why: goal, task, quest, objective,
    // progress, phase, area, crowd, reserved target, movement request, failure memory, route.
    static bool HandleBotBrainCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        WorldBrain::Describe(bot, handler);
        return true;
    }

    // Which picks of the bot's talent build the talent budget refuses, and why.
    static bool HandleBotTalentTestCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        if (handler)
            handler->PSendSysMessage("{}", BotTalentBuilds::DescribeBuildPicks(bot));
        return true;
    }

    // Navigation-mesh query from the bot's own position to a point: path type, point count, where the path really ends.
    static bool HandleBotPathTestCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, float x, float y, float z)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        for (bool force : { false, true })
        {
            PathGenerator path(bot);
            bool const ok = path.CalculatePath(x, y, z, force);
            auto const& pts = path.GetPath();
            G3D::Vector3 const end = path.GetActualEndPosition();
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("pathtest force={} ok={} type={} points={} length={:.0f} actualEnd=({:.0f}, {:.0f}, {:.0f}) from ({:.0f}, {:.0f}, {:.0f}) to ({:.0f}, {:.0f}, {:.0f})"),
                    force, ok, uint32(path.GetPathType()), pts.size(), path.getPathLength(), end.x, end.y, end.z,
                    bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), x, y, z);
        }
        return true;
    }

    // The danger map around a bot and the route it would take to a point: `.botcmd dangertest <guid> <x> <y>`.
    static bool HandleBotDangerTestCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, float x, float y)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        uint8 const level = bot->GetLevel();
        uint8 const team = uint8(bot->GetTeamId());
        handler->PSendSysMessage("{}", DangerMap::Summary());
        handler->PSendSysMessage(BotStrings::Tr("risk here {:.1f}, at the goal {:.1f} (level {}, team {})"), DangerMap::Risk(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), level, team),
            DangerMap::Risk(bot->GetMapId(), x, y, level, team), uint32(level), uint32(team));
        std::vector<DangerMap::Waypoint> route = DangerMap::Plan(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), x, y, level, team);
        std::string line;
        for (int i = 0; i <= 10; ++i)
        {
            float t = float(i) / 10.0f;
            line += Acore::StringFormat(" {:.0f}", DangerMap::Risk(bot->GetMapId(), bot->GetPositionX() + (x - bot->GetPositionX()) * t, bot->GetPositionY() + (y - bot->GetPositionY()) * t, level, team));
        }
        handler->PSendSysMessage(BotStrings::Tr("risk along the straight line, every tenth:{}"), line);
        handler->PSendSysMessage(BotStrings::Tr("route: {} waypoint(s)"), route.size());
        for (DangerMap::Waypoint const& w : route)
            handler->PSendSysMessage(BotStrings::Tr("  ({:.0f}, {:.0f}) risk {:.1f}"), w.x, w.y, DangerMap::Risk(bot->GetMapId(), w.x, w.y, level, team));
        return true;
    }

    // Marks a spot as one where bots died (test aid): `.botcmd dangernote <map> <x> <y> <times>`.
    static bool HandleBotDangerNoteCommand(ChatHandler* handler, uint32 mapId, float x, float y, uint32 times)
    {
        for (uint32 i = 0; i < std::min<uint32>(times, 10); ++i)
            DangerMap::NoteDeath(mapId, x, y);
        handler->PSendSysMessage(BotStrings::Tr("noted {} death(s) at map {} ({:.0f}, {:.0f})"), std::min<uint32>(times, 10), mapId, x, y);
        return true;
    }

    static bool HandleBotMovementCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        if (handler)
        {
            handler->PSendSysMessage("{}", BotMovement::Describe(bot));
            handler->PSendSysMessage("{}", BotMovement::DescribeHistory(bot));
        }
        return true;
    }

    // Population-wide counters of the open-world layer (quests, tasks, movement, reservations).
    static bool HandleBotWorldStatsCommand(ChatHandler* handler)
    {
        WorldBrain::DescribeGlobal(handler);
        return true;
    }

    static bool HandleBotProfileCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        BotAI::ReportProfile(bot, handler);
        return true;
    }

    // Why a bot may not use its abilities: ruleset, profile, per-ability resolution, form gating, real spellbook.
    static bool HandleBotAbilitiesCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        BotAI::ReportAbilities(bot, handler);
        return true;
    }

    static bool HandleBotResourcesCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Optional<uint32> spellId)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        if (spellId)
            BotAI::ReportSpellResources(bot, *spellId, handler);
        else
            BotAI::ReportResources(bot, handler);
        return true;
    }

    static bool HandleBotStrategyCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online bot with guid {}."), charLowGuid);
            return true;
        }
        BotAI::ReportStrategy(bot, handler);
        return true;
    }

    // Read-only: score items for a bot, split into the kit-weapon part and the total.
    static bool HandleBotItemFitCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Tail itemList)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            handler->PSendSysMessage(BotStrings::Tr("itemfit: bot {} is not online."), charLowGuid);
            return true;
        }
        std::istringstream stream{std::string(itemList)};
        uint32 entry;
        BotRole const role = BotAI::GetRole(bot->GetGUID());
        while (stream >> entry)
        {
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);
            if (!proto)
            {
                handler->PSendSysMessage(BotStrings::Tr("itemfit: item {} unknown."), entry);
                continue;
            }
            handler->PSendSysMessage(BotStrings::Tr("itemfit: item={} class={} sub={} inv={} kitFit={:.0f} total={:.0f}"), entry, proto->Class,
                proto->SubClass, proto->InventoryType, BotAI::WeaponKitFit(bot, proto), BotAI::ScoreItemForBot(bot, proto, role));
        }
        return true;
    }

    static bool HandleBotLearnSpecCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 specId)
    {
        sBotMgr->LearnSpecialization(charLowGuid, specId, handler);
        return true;
    }

    // Declared (coa_bot_role) vs live role report. The rebalance command writes the declared rows;
    // this command proves they apply at login and that no companion drifted.
    static bool HandleBotRolesCommand(ChatHandler* handler)
    {
        auto rows = BotRoleRoster::LoadAll();
        std::map<std::string, uint32> declared;
        std::map<uint32, std::string> declaredByGuid;
        for (auto const& [guid, assigned] : rows)
        {
            declared[BotRoleRoster::RoleName(assigned.role)]++;
            declaredByGuid[guid] = BotRoleRoster::RoleName(assigned.role);
        }

        std::map<std::string, uint32> live;
        uint32 online = 0;
        uint32 mismatches = 0;
        for (Player* bot : sBotMgr->GetOnlineBots())
        {
            if (!bot)
                continue;
            ++online;
            BotRole role = BotAI::GetRole(bot->GetGUID());
            char const* name = role == BotRole::Tank ? "tank" : role == BotRole::Healer ? "healer" : "dps";
            live[name]++;
            auto it = declaredByGuid.find(bot->GetGUID().GetCounter());
            if (it != declaredByGuid.end() && it->second != name)
                ++mismatches;
        }

        handler->PSendSysMessage(BotStrings::Tr("BotRoleRoster: declared rows={} tank={} healer={} dps={}"), rows.size(),
            declared["tank"], declared["healer"], declared["dps"]);
        handler->PSendSysMessage(BotStrings::Tr("BotRoleRoster: live online={} tank={} healer={} dps={} declared/live mismatches={}"),
            online, live["tank"], live["healer"], live["dps"], mismatches);
        if (rows.empty())
            handler->SendSysMessage(BotStrings::Tr("BotRoleRoster: no rows yet -- login falls back to the SpecBalance heuristics; run .botcmd rolesrebalance to declare the roster."));
        return true;
    }

    // Writes the whole companion roster in deterministic batches: tanks and healers are placed
    // before the DPS fill so scarce roles are never spent on DPS slots, each batch backs up the
    // rows it is about to overwrite, and a dry run prints the plan without writing anything.
    static bool HandleBotRolesRebalanceCommand(ChatHandler* handler, uint32 wantTanks, uint32 wantHealers,
        uint32 wantDps, Optional<uint8> batchSizeOpt, Optional<uint8> dryOpt)
    {
        uint32 const batchSize = std::max<uint32>(1, std::min<uint32>(batchSizeOpt.value_or(30), 30));
        bool const dryRun = dryOpt.value_or(0) != 0;

        QueryResult result = CharacterDatabase.Query(
            "SELECT c.guid, c.class FROM characters c WHERE c.account IN (SELECT accountId FROM coa_bot_accounts) ORDER BY c.guid");
        if (!result)
        {
            handler->SendSysMessage(BotStrings::Tr("BotRoleRoster: no companion characters found under coa_bot_accounts."));
            return false;
        }

        std::vector<BotRoleRoster::Candidate> candidates;
        do
        {
            Field* fields = result->Fetch();
            candidates.push_back(BotRoleRoster::Candidate{fields[0].Get<uint32>(), fields[1].Get<uint8>()});
        } while (result->NextRow());

        // An excluded class must never be written back into the roster: the old build happily
        // re-added every companion character it found, which is how stormbringer characters kept
        // reappearing after they had been excluded from spawning.
        std::unordered_set<uint8> const excludedClasses = BotClassPool::Merge(
            sConfigMgr->GetOption<std::string>("AiPlayerbot.ExcludedBotClasses", ""),
            sConfigMgr->GetOption<std::string>("CoaBots.ExcludedBotClasses", ""));
        size_t const candidatesBefore = candidates.size();
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
            [&excludedClasses](BotRoleRoster::Candidate const& candidate)
            {
                return !BotClassPool::AdmitsClass(excludedClasses, candidate.classId);
            }), candidates.end());
        uint32 const excludedCandidates = uint32(candidatesBefore - candidates.size());

        std::string const excludedSql = BotClassPool::ToSqlList(excludedClasses);
        auto joinGuids = [](std::vector<uint32> const& guids)
        {
            std::string joined;
            for (uint32 guid : guids)
            {
                if (!joined.empty())
                    joined += ",";
                joined += std::to_string(guid);
            }
            return joined;
        };

        // Rows an older build wrote for a class that is excluded now. They are collected here and
        // deleted after the dry-run gate, together with every other row the plan does not name.
        std::vector<uint32> staleRows;
        if (!excludedSql.empty())
        {
            if (QueryResult stale = CharacterDatabase.Query(
                "SELECT r.guid FROM coa_bot_role r JOIN characters c ON c.guid = r.guid WHERE c.class IN ({}) ORDER BY r.guid",
                excludedSql))
            {
                do
                    staleRows.push_back(stale->Fetch()[0].Get<uint32>());
                while (stale->NextRow());
            }
        }
        uint32 const prunedRows = uint32(staleRows.size());

        auto capable = [](uint8 classId, BotRoleRoster::Role role)
        {
            BotRole mapped = role == BotRoleRoster::Role::Tank ? BotRole::Tank
                : role == BotRoleRoster::Role::Healer ? BotRole::Healer
                : BotRole::Dps;
            return BotAI::FindSpecForRole(classId, mapped) != 0;
        };

        // The rebalance declares the roster, so the table has to end up holding exactly the planned
        // rows. Writing the plan alone never converges: overwriting the rows it names leaves every
        // other row in place, so a 100/100/150 run over a table a bigger run had filled kept the
        // extra guids (253 grew to 409 rows that way) and the excluded class kept the rows the old
        // build wrote for it. The reconciliation below deletes them, which is what makes a second
        // real run a no-op.
        BotRoleRoster::Plan const plan = BotRoleRoster::PlanAssignments(candidates, wantTanks, wantHealers, wantDps, capable);
        handler->PSendSysMessage(BotStrings::Tr("BotRoleRoster: plan candidates={} rows={} tank={} healer={} dps={} skipped={} batch={}"),
            candidates.size(), plan.rows.size(), plan.tanks, plan.healers, plan.dps, plan.skipped, batchSize);
        if (excludedCandidates || prunedRows)
            handler->PSendSysMessage(BotStrings::Tr("BotRoleRoster: excluded classes {} -- dropped {} candidate(s) and {} stale row(s)."),
                excludedSql.empty() ? "无" : excludedSql, excludedCandidates, prunedRows);
        for (std::string const& note : plan.notes)
            handler->SendSysMessage(BotStrings::Tr("BotRoleRoster: ") + note);
        if (dryRun)
        {
            handler->SendSysMessage(BotStrings::Tr("BotRoleRoster: dry run -- nothing written."));
            return true;
        }
        if (plan.rows.empty())
        {
            handler->SendSysMessage(BotStrings::Tr("BotRoleRoster: the plan is empty -- refusing to wipe coa_bot_role."));
            return false;
        }

        // Synchronous writes from here on: the reconciliation below reports counts read back from the
        // database right after the writes, so "written 350, table 350" is the state a login sees.
        // The backup holds plan rows only: both cleanups run before it is filled, so a row this run
        // removes lives in the execution log alone and cannot be restored from coa_bot_role_backup.
        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS coa_bot_role_backup (guid INT UNSIGNED NOT NULL, role VARCHAR(8) NOT NULL, "
            "spec INT UNSIGNED NOT NULL DEFAULT 0, backed_up_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP, PRIMARY KEY (guid))");

        uint32 removed = 0;
        if (!staleRows.empty())
        {
            CharacterDatabase.DirectExecute("DELETE FROM coa_bot_role WHERE guid IN ({})", joinGuids(staleRows));
            for (uint32 guid : staleRows)
                BotRoleRoster::Forget(guid);
            LOG_INFO("module.coa-playerbots", "BotRoleRoster: dropped {} row(s) of excluded classes.", staleRows.size());
            removed += uint32(staleRows.size());
        }

        std::vector<uint32> existing;
        if (QueryResult rows = CharacterDatabase.Query("SELECT guid FROM coa_bot_role ORDER BY guid"))
        {
            do
                existing.push_back(rows->Fetch()[0].Get<uint32>());
            while (rows->NextRow());
        }
        std::vector<uint32> const outside = BotRoleRoster::RowsOutsidePlan(existing, plan);
        if (!outside.empty())
        {
            CharacterDatabase.DirectExecute("DELETE FROM coa_bot_role WHERE guid IN ({})", joinGuids(outside));
            for (uint32 guid : outside)
                BotRoleRoster::Forget(guid);
            removed += uint32(outside.size());
            LOG_INFO("module.coa-playerbots",
                "BotRoleRoster: dropped {} row(s) the plan does not name (left over from an earlier run or a manual switch).",
                outside.size());
        }

        uint32 written = 0;
        for (size_t start = 0; start < plan.rows.size(); start += batchSize)
        {
            size_t const end = std::min(start + size_t(batchSize), plan.rows.size());
            std::vector<uint32> batchGuids;
            for (size_t i = start; i < end; ++i)
                batchGuids.push_back(plan.rows[i].guid);
            // Snapshot taken after both cleanups, so it records the roster the plan rewrites, never
            // the rows the reconciliation dropped.
            CharacterDatabase.DirectExecute(
                "INSERT IGNORE INTO coa_bot_role_backup (guid, role, spec) SELECT guid, role, spec FROM coa_bot_role WHERE guid IN ({})",
                joinGuids(batchGuids));
            for (size_t i = start; i < end; ++i)
            {
                BotRoleRoster::Assign(plan.rows[i].guid, plan.rows[i].role, plan.rows[i].spec);
                ++written;
            }
            LOG_INFO("module.coa-playerbots", "BotRoleRoster: rebalanced batch [{}-{}], total written {}.",
                start + 1, end, written);
        }

        QueryResult stats = CharacterDatabase.Query("SELECT role, COUNT(*) FROM coa_bot_role GROUP BY role");
        uint32 dbTanks = 0, dbHealers = 0, dbDps = 0;
        if (stats)
        {
            do
            {
                Field* fields = stats->Fetch();
                std::string const role = fields[0].Get<std::string>();
                uint32 const count = fields[1].Get<uint32>();
                if (role == "tank") dbTanks = count;
                else if (role == "healer") dbHealers = count;
                else if (role == "dps") dbDps = count;
            } while (stats->NextRow());
        }
        uint32 dbTotal = 0;
        if (QueryResult total = CharacterDatabase.Query("SELECT COUNT(*) FROM coa_bot_role"))
            dbTotal = total->Fetch()[0].Get<uint32>();
        handler->PSendSysMessage(BotStrings::Tr("BotRoleRoster: declared {} rows, wrote {}, removed {} -- coa_bot_role now {} row(s) tank={} healer={} dps={} (apply on next login/rebalance)."),
            plan.rows.size(), written, removed, dbTotal, dbTanks, dbHealers, dbDps);
        if (dbTotal != plan.rows.size() || dbTanks != plan.tanks || dbHealers != plan.healers || dbDps != plan.dps)
        {
            LOG_ERROR("module.coa-playerbots",
                "BotRoleRoster: NOT CONVERGED -- plan rows={} tank={} healer={} dps={} but coa_bot_role holds {} (tank {} healer {} dps {}).",
                plan.rows.size(), plan.tanks, plan.healers, plan.dps, dbTotal, dbTanks, dbHealers, dbDps);
            handler->PSendSysMessage(BotStrings::Tr("BotRoleRoster: NOT CONVERGED -- plan {} (tank {} healer {} dps {}) but the table holds {} (tank {} healer {} dps {}). Check the server log."),
                plan.rows.size(), plan.tanks, plan.healers, plan.dps, dbTotal, dbTanks, dbHealers, dbDps);
        }
        return true;
    }

    // Removes every companion whose class is excluded from the pool: it leaves any party it is in,
    // logs out, and its roster row is deleted. With the optional `delete` argument the character row
    // itself is hard-deleted as well (the same full wipe `purgeall` uses). Idempotent -- a second run
    // reports zero on all counts.
    static bool HandleBotPurgeExcludedCommand(ChatHandler* handler, Optional<std::string> mode)
    {
        std::string modeValue;
        if (mode)
        {
            modeValue = *mode;
            std::transform(modeValue.begin(), modeValue.end(), modeValue.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        }
        bool const deleteCharacters = modeValue == "delete";

        std::unordered_set<uint8> const excludedClasses = BotClassPool::Merge(
            sConfigMgr->GetOption<std::string>("AiPlayerbot.ExcludedBotClasses", ""),
            sConfigMgr->GetOption<std::string>("CoaBots.ExcludedBotClasses", ""));
        std::string const excludedSql = BotClassPool::ToSqlList(excludedClasses);
        if (excludedSql.empty())
        {
            handler->SendSysMessage(BotStrings::Tr("purgeexcluded: no class is excluded (AiPlayerbot.ExcludedBotClasses / CoaBots.ExcludedBotClasses are empty)."));
            return false;
        }

        QueryResult result = CharacterDatabase.Query(
            "SELECT c.guid, c.account FROM characters c WHERE c.class IN ({}) AND c.account IN (SELECT accountId FROM coa_bot_accounts) ORDER BY c.guid",
            excludedSql);
        if (!result)
        {
            handler->PSendSysMessage(BotStrings::Tr("purgeexcluded: no companion character of class {} is left."), excludedSql);
            return true;
        }

        std::vector<std::pair<ObjectGuid::LowType, uint32>> characters;
        do
        {
            Field* fields = result->Fetch();
            characters.emplace_back(fields[0].Get<uint32>(), fields[1].Get<uint32>());
        } while (result->NextRow());

        uint32 leftParties = 0;
        uint32 loggedOut = 0;
        for (auto const& [guid, accountId] : characters)
        {
            (void)accountId;
            Player* bot = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(guid));
            if (!bot)
                continue;
            if (bot->GetGroup())
            {
                bot->RemoveFromGroup(GROUP_REMOVEMETHOD_LEAVE);
                ++leftParties;
            }
            sBotMgr->DespawnBot(guid, handler);
            ++loggedOut;
        }

        CharacterDatabase.Execute("DELETE r FROM coa_bot_role r JOIN characters c ON c.guid = r.guid WHERE c.class IN ({})", excludedSql);

        // `purgeexcluded delete` also removes the character rows. A roster-only purge leaves the
        // excluded characters on disk (still spawnable by guid before the SpawnBot class guard),
        // so the full wipe is an explicit second step, not the default.
        uint32 deletedCharacters = 0;
        if (deleteCharacters)
        {
            for (auto const& [guid, accountId] : characters)
            {
                // Same hard delete purgeall uses: deleteFinally=true, no recycle-bin row for a bot.
                Player::DeleteFromDB(guid, accountId, true, true);
                ++deletedCharacters;
            }
        }

        handler->PSendSysMessage(BotStrings::Tr("purgeexcluded: class {} -- {} companion(s) found, {} left their party, {} logged out, "
                                 "roster rows deleted, {} character(s) deleted."),
            excludedSql, characters.size(), leftParties, loggedOut, deletedCharacters);
        if (!deleteCharacters)
            handler->SendSysMessage(BotStrings::Tr("purgeexcluded: characters stay on disk; run 'purgeexcluded delete' to remove them too."));
        return true;
    }

    static bool HandleBotRolesSwitchCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string roleName,
        Optional<uint8> forceOpt)
    {
        BotRoleRoster::Role role;
        if (!BotRoleRoster::ParseRole(roleName, role))
        {
            handler->PSendSysMessage(BotStrings::Tr("roleswitch: unknown role '{}' (tank|healer|dps)."), roleName);
            return false;
        }

        Player* bot = nullptr;
        for (Player* candidate : sBotMgr->GetOnlineBots())
        {
            if (candidate && candidate->GetGUID().GetCounter() == charLowGuid)
            {
                bot = candidate;
                break;
            }
        }
        if (!bot)
        {
            handler->PSendSysMessage(BotStrings::Tr("roleswitch: guid {} is not an online companion."), charLowGuid);
            return false;
        }

        return BotRoleSwitch::TrySwitch(bot, role, "manual .botcmd roleswitch", handler, forceOpt.value_or(0) != 0);
    }

    // Debug/testing entry points for the manual movement commands the bot-control addon
    // drives via docs/addon-protocol.md's FOLLOW/STAY/STOPATTACK verbs -- no console/RA
    // equivalent existed to exercise BotAI::SetManualCommand/StopAttack without a real client
    // addon, same reasoning as .botcmd setrole/checkrole for the role system.
    static bool HandleBotFollowCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* commander = handler && handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        BotAI::SetManualCommand(ObjectGuid::Create<HighGuid::Player>(charLowGuid), BotManualCommand::Follow,
            ObjectGuid::Empty, commander ? commander->GetGUID() : ObjectGuid::Empty);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guid {} set to manual command Follow."), charLowGuid);
        return true;
    }

    static bool HandleBotStayCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::SetManualCommand(ObjectGuid::Create<HighGuid::Player>(charLowGuid), BotManualCommand::Stay);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guid {} set to manual command Stay."), charLowGuid);
        return true;
    }

    static bool HandleBotStopAttackCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::StopAttack(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guid {} attack stopped, manual command reset."), charLowGuid);
        return true;
    }

    static bool HandleBotKillCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->Kill(charLowGuid, handler);
        return true;
    }

    static bool HandleBotFormationCommand(ChatHandler* handler, std::string const& formationName)
    {
        Player* player = handler->GetPlayer();
        if (!player)
        {
            handler->SendSysMessage(BotStrings::Tr("This command can only be used in-game."));
            return true;
        }

        Group* group = player->GetGroup();
        if (!group)
        {
            handler->SendSysMessage(BotStrings::Tr("You are not in a group."));
            return true;
        }

        if (group->GetLeaderGUID() != player->GetGUID())
        {
            handler->SendSysMessage(BotStrings::Tr("Only the group leader can set formation."));
            return true;
        }

        BotGroupFormation formation = ParseFormation(formationName);
        sBotMgr->SetGroupFormation(player->GetGUID(), formation);
        handler->PSendSysMessage(BotStrings::Tr("Bot formation set to: {}"), FormationToString(formation));

        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            Player* member = itr->GetSource();
            if (member && member != player && sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
            {
                if (member->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE)
                {
                    BotMovement::Follow(member, MoveOwner::Travel, player, BotAI::ComputeFollowDistance(member), BotAI::ComputeFollowAngle(member));
                }
            }
        }

        return true;
    }

    static bool HandleBotAutoDungeonCommand(ChatHandler* handler, std::string const& stateStr)
    {
        Player* player = handler->GetPlayer();
        if (!player)
        {
            handler->SendSysMessage(BotStrings::Tr("Command only available in-game."));
            return true;
        }

        Group* group = player->GetGroup();
        if (!group)
        {
            handler->SendSysMessage(BotStrings::Tr("You are not in a group."));
            return true;
        }

        if (group->GetLeaderGUID() != player->GetGUID())
        {
            handler->SendSysMessage(BotStrings::Tr("Only the group leader can toggle auto-dungeon mode."));
            return true;
        }

        bool enable = (stateStr == "on" || stateStr == "1" || stateStr == "true" || stateStr == "enable");
        sBotMgr->SetAutoDungeonMode(player->GetGUID(), enable);
        handler->PSendSysMessage(BotStrings::Tr("Auto-dungeon mode: {}"), enable ? "已开启" : "已关闭");

        if (!enable)
        {
            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                Player* member = itr->GetSource();
                if (member && member != player && sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
                {
                    BotMovement::Follow(member, MoveOwner::Travel, player, BotAI::ComputeFollowDistance(member), BotAI::ComputeFollowAngle(member));
                }
            }
        }

        return true;
    }

    // Lets any external tool that spawns a character through .botcmd spawnbot (reusing this
    // module's chassis for convenience, not because it wants an autonomous bot) immediately
    // opt that guid out of BotAI's own combat AI, closing the race window between "character
    // finishes logging in" and "the caller gets around to taking manual control of it" --
    // see BotAI::SetSuspended's doc comment for why this matters (AscensionClassTester hit a
    // real crash from exactly this gap).
    static bool HandleBotSuspendCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::SetSuspended(ObjectGuid::Create<HighGuid::Player>(charLowGuid), true);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guid {} BotAI suspended."), charLowGuid);
        return true;
    }

    static bool HandleBotResumeCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::SetSuspended(ObjectGuid::Create<HighGuid::Player>(charLowGuid), false);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guid {} BotAI resumed."), charLowGuid);
        return true;
    }

    static bool HandleBotEncounterCommand(ChatHandler* handler, Tail args)
    {
        std::string text(args);
        std::istringstream iss(text);
        std::string subcmd;
        iss >> subcmd;

        if (subcmd.empty() || subcmd == "stats" || subcmd == "status")
        {
            if (handler)
                handler->PSendSysMessage("{}", WorldEncounterDirector::DescribeStats());
            return true;
        }

        if (subcmd == "list")
        {
            if (handler)
                handler->PSendSysMessage("{}", WorldEncounterDirector::DescribeActiveList());
            return true;
        }

        if (subcmd == "debug")
        {
            std::string toggle;
            iss >> toggle;
            bool enable = (toggle == "1" || toggle == "on" || toggle == "true" ||
                          (toggle.empty() && !WorldEncounterDirector::IsDebugLogging()));
            WorldEncounterDirector::SetDebugLogging(enable);
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("DynamicEncounters: debug logging {}."), enable ? "开" : "关");
            return true;
        }

        if (subcmd == "cooldown")
        {
            std::string action;
            std::string playerToken;
            iss >> action >> playerToken;
            ObjectGuid playerGuid;
            if (!playerToken.empty())
            {
                uint32 guidLow = static_cast<uint32>(std::strtoul(playerToken.c_str(), nullptr, 10));
                if (guidLow != 0)
                    playerGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
                else if (Player* p = ObjectAccessor::FindPlayerByName(playerToken))
                    playerGuid = p->GetGUID();
            }
            WorldEncounterDirector::ResetCooldowns(playerGuid);
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("DynamicEncounters: cooldowns reset."));
            return true;
        }

        if (subcmd == "validate")
        {
            uint32 guidLow = 0;
            iss >> guidLow;
            ObjectGuid botGuid;
            if (guidLow != 0)
                botGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
            else if (handler && handler->getSelectedPlayer())
                botGuid = handler->getSelectedPlayer()->GetGUID();

            if (botGuid.IsEmpty())
            {
                if (handler)
                    handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd encounter validate <botGuidLow>"));
                return true;
            }
            std::string summary;
            bool ok = WorldEncounterDirector::ValidateEncounterCleanup(botGuid, summary);
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("Bot {} cleanup validation: {} ({})"), botGuid.GetCounter(), ok ? "通过" : "未通过", summary);
            return true;
        }

        if (subcmd == "reload")
        {
            WorldEncounterDirector::LoadConfig();
            if (handler)
                handler->SendSysMessage(BotStrings::Tr("DynamicEncounters: configuration reloaded."));
            return true;
        }

        if (subcmd == "bot")
        {
            uint32 guidLow = 0;
            iss >> guidLow;
            ObjectGuid botGuid;
            if (guidLow != 0)
                botGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
            else if (handler && handler->getSelectedPlayer())
                botGuid = handler->getSelectedPlayer()->GetGUID();

            if (botGuid.IsEmpty())
            {
                if (handler)
                    handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd encounter bot <botGuidLow>"));
                return true;
            }
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("Bot {}: {}"), botGuid.GetCounter(), WorldEncounterDirector::DescribeBot(botGuid));
            return true;
        }

        if (subcmd == "memory" || subcmd == "bounty" || subcmd == "nemesis")
        {
            uint32 guidLow = 0;
            iss >> guidLow;
            ObjectGuid playerGuid;
            if (guidLow != 0)
                playerGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
            else if (handler && handler->getSelectedPlayer())
                playerGuid = handler->getSelectedPlayer()->GetGUID();
            else if (handler && handler->GetPlayer())
                playerGuid = handler->GetPlayer()->GetGUID();

            if (playerGuid.IsEmpty())
            {
                if (handler)
                    handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd encounter memory [playerGuidLow]"));
                return true;
            }
            if (handler)
                handler->PSendSysMessage("{}", WorldEncounterDirector::DescribeBountyAndNemesis(playerGuid));
            return true;
        }

        if (subcmd == "stop")
        {
            std::string targetToken;
            iss >> targetToken;
            if (targetToken == "all" || targetToken.empty())
            {
                uint32 stopped = WorldEncounterDirector::StopAllEncounters();
                if (handler)
                    handler->PSendSysMessage(BotStrings::Tr("DynamicEncounters: stopped {} active encounter(s)."), stopped);
                return true;
            }

            uint64 id = std::strtoull(targetToken.c_str(), nullptr, 10);
            std::string msg;
            WorldEncounterDirector::StopEncounter(id, msg);
            if (handler)
                handler->PSendSysMessage("{}", msg);
            return true;
        }

        if (subcmd == "start")
        {
            std::string typeToken;
            std::string playerToken;
            iss >> typeToken >> playerToken;
            EncounterType type = ParseEncounterType(typeToken);
            if (type == EncounterType::None)
            {
                if (handler)
                    handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd encounter start <assassin|watcher|skirmish|ambush|bounty|nemesis|duel|caravan|deserter|hunter_prey|rival_party|rare_hunter|mystery> [playerNameOrGuid]"));
                return true;
            }

            Player* targetPlayer = nullptr;
            if (!playerToken.empty())
            {
                uint32 guidLow = static_cast<uint32>(std::strtoul(playerToken.c_str(), nullptr, 10));
                if (guidLow != 0)
                    targetPlayer = ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(guidLow));
                if (!targetPlayer)
                    targetPlayer = ObjectAccessor::FindPlayerByName(playerToken);
            }
            else if (handler)
            {
                targetPlayer = handler->getSelectedPlayer();
                if (!targetPlayer)
                    targetPlayer = handler->GetPlayer();
            }

            if (!targetPlayer)
            {
                if (handler)
                    handler->SendSysMessage(BotStrings::Tr("DynamicEncounters: target/anchor player not found online."));
                return true;
            }

            std::string msg;
            WorldEncounterDirector::ForceStartEncounter(type, targetPlayer, msg);
            if (handler)
                handler->PSendSysMessage("{}", msg);
            return true;
        }

        if (handler)
            handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd encounter <status|list|bot|validate|memory|start|stop|debug|cooldown|reload>"));
        return true;
    }

    static bool HandleBotDialogueCommand(ChatHandler* handler, Tail args)
    {
        std::string text(args);
        std::istringstream iss(text);
        std::string subcmd;
        iss >> subcmd;

        if (subcmd.empty() || subcmd == "help" || subcmd == "status")
        {
            if (handler)
            {
                handler->PSendSysMessage(BotStrings::Tr("BotDialogue: pools active beats={}, debug={}"),
                    sBotDialogueMgr.GetPool().BeatCount(),
                    sBotDialogueMgr.IsDebugLogging() ? "开" : "关");
                handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd dialogue <reload|debug on/off|say <beat>|status>"));
            }
            return true;
        }

        if (subcmd == "reload")
        {
            sBotDialogueMgr.LoadAllData();
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotDialogue: reloaded data pools. Total active beats: {}"),
                    sBotDialogueMgr.GetPool().BeatCount());
            return true;
        }

        if (subcmd == "debug")
        {
            std::string toggle;
            iss >> toggle;
            bool enable = (toggle == "1" || toggle == "on" || toggle == "true");
            sBotDialogueMgr.SetDebugLogging(enable);
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotDialogue: debug logging {}"), enable ? "已开启" : "已关闭");
            return true;
        }

        if (subcmd == "say")
        {
            std::string beatStr;
            iss >> beatStr;
            DialogueBeat beat = DialogueUtils::StringToBeat(beatStr);
            if (beat == DialogueBeat::None)
            {
                if (handler)
                    handler->PSendSysMessage(BotStrings::Tr("BotDialogue: unknown beat '{}'"), beatStr);
                return true;
            }

            Player* speaker = nullptr;
            if (handler)
                speaker = handler->getSelectedPlayer();
            if (!speaker && handler)
                speaker = handler->GetPlayer();

            if (!speaker)
            {
                if (handler)
                    handler->SendSysMessage(BotStrings::Tr("BotDialogue: select a bot or player first."));
                return true;
            }

            DialogueContext ctx;
            ctx.speaker = speaker;
            ctx.channel = DialogueChannel::Say;
            ctx.priority = DialoguePriority::High;
            ctx.listener = handler ? handler->GetPlayer() : nullptr;

            bool ok = sBotDialogueMgr.Emit(beat, ctx, GameTime::GetGameTimeMS().count());
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotDialogue: emit beat '{}' -> {}"), beatStr, ok ? "成功" : "被抑制");
            return true;
        }

        if (handler)
            handler->SendSysMessage(BotStrings::Tr("Usage: .botcmd dialogue <reload|debug on/off|say <beat>|status>"));
        return true;
    }
};

void AddSC_botcmd_commandscript()
{
    new botcmd_commandscript();
}
