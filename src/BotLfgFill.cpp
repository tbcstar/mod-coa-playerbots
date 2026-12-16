#include "BotGear.h"
/*
 * mod-coa-playerbots
 *
 * BotLfgFill: Intelligent auto-fill for Dungeon Finder queues.
 * Hardened for Round 2.1:
 * - Strict intent gating (BOT_FILL only; MATCHMAKING & CURRENT_PARTY bypass bots)
 * - Multi-role player assignment solver
 * - Partial group role-aware fill (1 Tank, 1 Healer, 3 DPS)
 * - Operation ownership and cleanup tracking (LfgFillOperationId)
 * - Bot creation attempt limits
 * - GlobalScript registration with HasLfgAutoFillProvider()
 */

#include "engine/BotDebugLog.h"
#include "BotLfgFill.h"
#include "BotAI.h"
#include "BotMgr.h"
#include "BotSpawnRandom.h"
#include "ClassSpecRoles.h"
#include "Config.h"
#include "DBCStores.h"
#include "GameTime.h"
#include "Group.h"
#include "LFGMgr.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "WorldPacket.h"
#include "WorldScript.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
constexpr std::array<uint8, 5> ALLIANCE_RACES = { 1, 3, 4, 7, 11 };
constexpr std::array<uint8, 5> HORDE_RACES = { 2, 5, 6, 8, 10 };

// Guards against this file's own bots' JoinLfg calls re-triggering PLAYERHOOK_CAN_JOIN_LFG and
// cascading into filling for a fill-bot's own join.
bool filling = false;

struct PendingLfgBotJoin
{
    ObjectGuid::LowType guid;
    uint8 roleBit;
    lfg::LfgDungeonSet dungeons;
    uint32 ageMs = 0;
    uint64 opId = 0;
};
std::vector<PendingLfgBotJoin> pendingLogins;

// A real player who queued for a dungeon, waiting out the grace window before companions top the
// queue up. Waiting (instead of filling on the spot) keeps a normal match between real players
// possible: anyone who forms a party with them inside the window wins, and the fill is dropped.
struct PendingPlayerFill
{
    ObjectGuid player;
    uint8 roles;
    lfg::LfgDungeonSet dungeons;
    uint32 ageMs = 0;
    uint32 nextAttemptMs = 0;
};
std::vector<PendingPlayerFill> pendingPlayerFills;

// A bot that has joined the LFG queue -- watched every tick until it either enters
// LFG_STATE_PROPOSAL (accepted immediately) or leaves LFG_STATE_NONE some other way (dropped).
std::vector<ObjectGuid::LowType> queuedBots;

enum class LfgFillOperationState : uint8
{
    ACTIVE = 0,
    COMPLETED = 1,
    FAILED = 2,
    CANCELLED = 3
};

struct LfgFillOperation
{
    uint64 id{0};
    ObjectGuid initiator;
    ObjectGuid groupGuid;
    std::unordered_set<ObjectGuid::LowType> spawnedBotGuids;
    std::unordered_set<ObjectGuid::LowType> queuedBotGuids;
    uint32 creationAttempts{0};
    uint32 ageMs{0};
    LfgFillOperationState state{LfgFillOperationState::ACTIVE};
};

std::atomic<uint64> s_nextOpId{1};
std::unordered_map<uint64, LfgFillOperation> activeOperations;
std::unordered_map<ObjectGuid, uint64> initiatorToOpId;

std::mt19937& Rng()
{
    static std::mt19937 rng(std::random_device{}());
    return rng;
}

uint8 PickRaceForTeam(TeamId team)
{
    auto const& races = (team == TEAM_ALLIANCE) ? ALLIANCE_RACES : HORDE_RACES;
    std::uniform_int_distribution<size_t> dist(0, races.size() - 1);
    return races[dist(Rng())];
}

bool BotMatchesRole(Player* bot, uint8 roleBit)
{
    BotRole role = BotAI::GetRole(bot->GetGUID());
    switch (roleBit)
    {
        case lfg::PLAYER_ROLE_TANK:   return role == BotRole::Tank;
        case lfg::PLAYER_ROLE_HEALER: return role == BotRole::Healer;
        case lfg::PLAYER_ROLE_DAMAGE: return role == BotRole::Dps || role == BotRole::Support;
        default: return false;
    }
}

bool JoinBotToLfg(Player* bot, uint8 roleBit, lfg::LfgDungeonSet dungeons, uint64 opId)
{
    filling = true;
    if (bot->GetPlayerSetting("coa.bot.gear", 0).value != 0)
    {
        bot->UpdatePlayerSetting("coa.bot.gear", 0, 0);
        BotGear::Queue(bot);
    }
    sLFGMgr->JoinLfg(bot, roleBit, dungeons, "");
    filling = false;

    if (sLFGMgr->GetState(bot->GetGUID()) != lfg::LFG_STATE_QUEUED)
    {
        LOG_INFO("module.coa-playerbots.lfgfill",
            "BotLfgFill: bot '{}' (role {}) was rejected from the LFG queue (not eligible for this dungeon?).",
            bot->GetName(), roleBit);
        return false;
    }

    LOG_INFO("module.coa-playerbots.lfgfill", "BotLfgFill: bot '{}' (role {}) joined the LFG queue (op {}).",
        bot->GetName(), roleBit, opId);
    // Tagged at the moment the fill really queued it, so the pool can recycle it as soon as the run
    // ends (BotMgr::IsLfgFillGroupOver) instead of holding it for the party-leave delay.
    sBotMgr->MarkBotPoolSource(bot, BotMgr::BotPoolSource::Fill);
    queuedBots.push_back(bot->GetGUID().GetCounter());

    if (opId > 0)
    {
        auto it = activeOperations.find(opId);
        if (it != activeOperations.end())
            it->second.queuedBotGuids.insert(bot->GetGUID().GetCounter());
    }

    return true;
}

void FillRole(uint8 roleBit, TeamId team, lfg::LfgDungeonSet const& dungeons, ObjectGuid excludeGuid,
    std::vector<ObjectGuid>& attemptedThisPass, uint64 opId)
{
    if (!sBotMgr->BotsEnabled())
        return;

    std::vector<Player*> eligible;
    for (Player* bot : sBotMgr->GetOnlineBots())
    {
        if (bot->GetGUID() == excludeGuid)
            continue;
        if (bot->GetTeamId() != team || !bot->IsAlive())
            continue;
        if (bot->GetGroup() || sBotMgr->IsProtectedBot(bot))
            continue;
        if (sLFGMgr->GetState(bot->GetGUID()) != lfg::LFG_STATE_NONE)
            continue;
        eligible.push_back(bot);
    }
    std::shuffle(eligible.begin(), eligible.end(), Rng());

    auto tryJoin = [&](Player* bot) -> bool
    {
        if (std::find(attemptedThisPass.begin(), attemptedThisPass.end(), bot->GetGUID()) != attemptedThisPass.end())
            return false;
        attemptedThisPass.push_back(bot->GetGUID());
        return JoinBotToLfg(bot, roleBit, dungeons, opId);
    };

    LOG_INFO("module.coa-playerbots.lfgfill", "BotLfgFill: looking for a role {} bot among {} idle online bots of team {}.", uint32(roleBit), eligible.size(), uint32(team));
    // Pass 1: an idle bot already spec'd for this role.
    for (Player* bot : eligible)
    {
        if (BotMatchesRole(bot, roleBit) && tryJoin(bot))
            return;
    }

    // Pass 2, Tank/Healer only: respec a random idle bot of some OTHER role into this one.
    if (roleBit == lfg::PLAYER_ROLE_TANK || roleBit == lfg::PLAYER_ROLE_HEALER)
    {
        BotRole neededRole = (roleBit == lfg::PLAYER_ROLE_TANK) ? BotRole::Tank : BotRole::Healer;
        for (Player* bot : eligible)
        {
            if (std::find(attemptedThisPass.begin(), attemptedThisPass.end(), bot->GetGUID()) != attemptedThisPass.end())
                continue;
            uint32 spec = BotAI::FindSpecForRole(bot->getClass(), neededRole);
            if (!spec)
                continue;

            LOG_DEBUG("module.coa-playerbots",
                "BotLfgFill: respeccing bot '{}' to spec {} for {} role.",
                bot->GetName(), spec, roleBit == lfg::PLAYER_ROLE_TANK ? "tank" : "healer");
            sBotMgr->LearnSpecialization(bot->GetGUID().GetCounter(), spec, nullptr);

            if (tryJoin(bot))
                return;
        }

        LOG_INFO("module.coa-playerbots.lfgfill",
            "BotLfgFill: no online {} bot available for team {} (trying offline pool).",
            roleBit == lfg::PLAYER_ROLE_TANK ? "tank" : "healer", uint32(team));
    }

    // Pass 3: Damage role. Try every remaining eligible candidate.
    for (Player* bot : eligible)
    {
        if (tryJoin(bot))
            return;
    }

    // Pass 4: Reuse existing offline bot if available, or spawn a new random bot if attempts allow.
    auto itOp = activeOperations.find(opId);
    if (itOp != activeOperations.end() && itOp->second.creationAttempts >= 5)
    {
        LOG_WARN("module.coa-playerbots", "BotLfgFill: op {} reached creation limit (5), aborting new bot spawn.", opId);
        return;
    }

    std::unordered_set<ObjectGuid::LowType> excludedGuids;
    for (auto const& p : pendingLogins)
        excludedGuids.insert(p.guid);

    uint8 minLvl = 1;
    uint8 maxLvl = 80;
    for (uint32 dId : dungeons)
    {
        if (LFGDungeonEntry const* d = sLFGDungeonStore.LookupEntry(dId))
        {
            if (d->MinLevel > minLvl)
                minLvl = d->MinLevel;
            if (d->MaxLevel && d->MaxLevel < maxLvl)
                maxLvl = d->MaxLevel;
        }
    }

    ObjectGuid::LowType candidateGuid = sBotMgr->FindEligibleOfflineBot(team, minLvl, maxLvl, excludedGuids);
    if (candidateGuid)
    {
        if (itOp != activeOperations.end())
        {
            ++itOp->second.creationAttempts;
            itOp->second.spawnedBotGuids.insert(candidateGuid);
        }
        sBotMgr->SpawnBot(candidateGuid, nullptr);
        pendingLogins.push_back({ candidateGuid, roleBit, dungeons, 0, opId });
        return;
    }

    // PB-001: never create new bot accounts or characters when the existing pool has no eligible bot.
    LOG_DEBUG("module.coa-playerbots",
        "BotLfgFill: no eligible existing bot for team {} role {} (levels {}-{}); skipping without creating new bots.",
        uint32(team), roleBit, uint32(minLvl), uint32(maxLvl));
}

void ProcessPendingLogins(uint32 diff)
{
    constexpr uint32 PENDING_LOGIN_TIMEOUT_MS = 30000;
    for (auto it = pendingLogins.begin(); it != pendingLogins.end();)
    {
        it->ageMs += diff;
        if (Player* bot = sBotMgr->FindBotPlayer(it->guid))
        {
            JoinBotToLfg(bot, it->roleBit, it->dungeons, it->opId);
            it = pendingLogins.erase(it);
        }
        else if (it->ageMs > PENDING_LOGIN_TIMEOUT_MS)
        {
            LOG_ERROR("module.coa-playerbots", "BotLfgFill: reserve bot (guid {}) never logged in, giving up.", it->guid);
            it = pendingLogins.erase(it);
        }
        else
            ++it;
    }
}

// Tops a real player's dungeon-finder group up with companions once the grace window has passed
// without a natural match. Only existing bots of the player's own team may join; no real player's
// character is ever queued, controlled or modified here, and nothing is created on this path (PB-001).
void ProcessPlayerFills(uint32 diff)
{
    // On-demand population: companions are only considered after the longer Lazy.LfgWaitSeconds
    // instead of the normal short top-up window -- see CoaBots.Lazy.* in the conf.
    uint32 waitMs = sConfigMgr->GetOption<uint32>("CoaBots.LfgFill.PlayerQueue.WaitMs", 15000);
    if (sBotMgr->LazyOnDemandMode())
        waitMs = sConfigMgr->GetOption<uint32>("CoaBots.Lazy.LfgWaitSeconds", 180) * 1000;

    for (auto it = pendingPlayerFills.begin(); it != pendingPlayerFills.end();)
    {
        it->ageMs += diff;

        Player* player = ObjectAccessor::FindConnectedPlayer(it->player);
        if (!player || sLFGMgr->GetState(it->player) != lfg::LFG_STATE_QUEUED)
        {
            // Left the queue, got a natural party, logged out or went offline -- nothing to fill.
            LOG_INFO("module.coa-playerbots.lfgfill",
                "BotLfgFill: companion top-up for '{}' cancelled (player gone or no longer queued).",
                player ? player->GetName() : std::to_string(it->player.GetCounter()));
            it = pendingPlayerFills.erase(it);
            continue;
        }

        if (it->ageMs < waitMs || it->ageMs < it->nextAttemptMs)
        {
            ++it;
            continue;
        }

        std::vector<BotLfgFill::RealMemberRole> memberRoles;
        if (Group* grp = player->GetGroup())
        {
            if (grp->GetMembersCount() >= 5)
            {
                it = pendingPlayerFills.erase(it);
                continue;
            }
            for (GroupReference* memberItr = grp->GetFirstMember(); memberItr != nullptr; memberItr = memberItr->next())
            {
                if (Player* member = memberItr->GetSource())
                {
                    uint8 r = sLFGMgr->GetRoles(member->GetGUID());
                    memberRoles.push_back({ r ? r : static_cast<uint8>(lfg::PLAYER_ROLE_DAMAGE) });
                }
            }
        }
        else
        {
            memberRoles.push_back({ it->roles ? it->roles : static_cast<uint8>(lfg::PLAYER_ROLE_DAMAGE) });
        }

        BotLfgFill::RoleAssignmentResult const plan = BotLfgFill::SolvePartyRoles(memberRoles);
        uint32 const totalBotsNeeded = plan.tankBotsNeeded + plan.healerBotsNeeded + plan.dpsBotsNeeded;
        if (totalBotsNeeded == 0)
        {
            it = pendingPlayerFills.erase(it);
            continue;
        }

        LOG_INFO("module.coa-playerbots.lfgfill",
            "BotLfgFill: player '{}' waited {}ms in the dungeon finder; topping up with {} companion(s) "
            "({} tank, {} healer, {} damage).",
            player->GetName(), it->ageMs, totalBotsNeeded, plan.tankBotsNeeded, plan.healerBotsNeeded, plan.dpsBotsNeeded);

        uint64 const opId = s_nextOpId++;
        LfgFillOperation op;
        op.id = opId;
        op.initiator = it->player;
        if (Group* grp = player->GetGroup())
            op.groupGuid = grp->GetGUID();
        activeOperations[opId] = op;
        initiatorToOpId[it->player] = opId;

        lfg::LfgDungeonSet const dungeonsCopy = it->dungeons;
        TeamId const team = player->GetTeamId();
        ObjectGuid const initiator = it->player;
        std::vector<ObjectGuid> attemptedThisPass;

        if (plan.tankBotsNeeded > 0)
            FillRole(lfg::PLAYER_ROLE_TANK, team, dungeonsCopy, initiator, attemptedThisPass, opId);
        if (plan.healerBotsNeeded > 0)
            FillRole(lfg::PLAYER_ROLE_HEALER, team, dungeonsCopy, initiator, attemptedThisPass, opId);
        for (uint32 i = 0; i < plan.dpsBotsNeeded; ++i)
            FillRole(lfg::PLAYER_ROLE_DAMAGE, team, dungeonsCopy, initiator, attemptedThisPass, opId);

        if (attemptedThisPass.empty())
        {
            // The pool was empty or every candidate was busy: keep the player queued and retry
            // after the backoff instead of silently dropping the request after a single miss.
            uint32 const retryMs = sConfigMgr->GetOption<uint32>("CoaBots.Lazy.RetrySeconds", 30) * 1000;
            it->nextAttemptMs = it->ageMs + retryMs;
            LOG_INFO("module.coa-playerbots.lfgfill",
                "BotLfgFill: no companion was available for '{}' after {}ms; retrying in {}s.",
                player->GetName(), it->ageMs, retryMs / 1000);
            ++it;
            continue;
        }

        it = pendingPlayerFills.erase(it);
    }
}

void ProcessQueuedBots()
{
    for (auto it = queuedBots.begin(); it != queuedBots.end();)
    {
        ObjectGuid guid = ObjectGuid::Create<HighGuid::Player>(*it);
        Player* bot = ObjectAccessor::FindConnectedPlayer(guid);
        if (!bot)
        {
            it = queuedBots.erase(it);
            continue;
        }

        if (bot->IsBeingTeleportedNear() || bot->IsBeingTeleportedFar())
            sBotMgr->QueueTeleportAck(bot->GetSession());

        lfg::LfgState state = sLFGMgr->GetState(guid);
        if (state == lfg::LFG_STATE_PROPOSAL)
        {
            uint32 proposalId = sLFGMgr->GetProposalIdForPlayer(guid);
            if (proposalId)
            {
                sLFGMgr->UpdateProposal(proposalId, guid, true);
                LOG_INFO("module.coa-playerbots.lfgfill", "BotLfgFill: bot '{}' accepted LFG proposal {}.",
                    bot->GetName(), proposalId);
            }
            it = queuedBots.erase(it);
            continue;
        }

        if (state != lfg::LFG_STATE_QUEUED)
        {
            it = queuedBots.erase(it);
            continue;
        }

        ++it;
    }
}

std::unordered_set<ObjectGuid::LowType> roleCheckAnswered;
std::unordered_set<ObjectGuid::LowType> proposalAccepted;

// A role check that times out leaves no trace on the core side, so watch each group's membership and which
// members this module answered to be able to name the ones that never did.
struct RoleCheckWatch
{
    std::unordered_set<ObjectGuid::LowType> members;
    std::unordered_set<ObjectGuid::LowType> answered;
};
std::unordered_map<ObjectGuid, RoleCheckWatch> roleCheckWatches;

std::string FormatMissingRoleCheckMembers(RoleCheckWatch const& watch)
{
    std::string missing;
    for (ObjectGuid::LowType guid : watch.members)
    {
        if (watch.answered.count(guid))
            continue;
        if (!missing.empty())
            missing += ", ";
        missing += std::to_string(guid);
    }
    return missing;
}

uint8 RoleBitFor(Player* bot)
{
    switch (BotAI::GetRole(bot->GetGUID()))
    {
        case BotRole::Tank:   return lfg::PLAYER_ROLE_TANK;
        case BotRole::Healer: return lfg::PLAYER_ROLE_HEALER;
        default:              return lfg::PLAYER_ROLE_DAMAGE;
    }
}

// When the dungeon finder has formed a group and put it in LFG_STATE_DUNGEON, LFGMgr teleports every member once. A bot that cannot take that
// one teleport (in combat, falling or flying on a mount, dead, still arriving from an earlier teleport) used to stay where it was, and the
// player waited at the dungeon door for a group that never came. Try again every few seconds until the bot is on the dungeon's map.
struct LfgTeleportRetry
{
    uint32 firstSeenMs{0};
    uint32 nextAtMs{0};
    uint8 tries{0};
    bool arrived{false};
};
std::unordered_map<ObjectGuid::LowType, LfgTeleportRetry> lfgTeleportRetry;

void RetryLfgTeleport(Player* bot, Group* grp)
{
    constexpr uint8 MAX_TRIES = 12;
    constexpr uint32 RETRY_MS = 4000;
    constexpr uint32 WINDOW_MS = 60000; // after this the group is no longer "just formed": a bot that left on its own is left alone
    ObjectGuid::LowType const low = bot->GetGUID().GetCounter();
    lfg::LFGDungeonData const* dungeon = sLFGMgr->GetLFGDungeon(sLFGMgr->GetDungeon(grp->GetGUID()));
    if (!dungeon)
        return;

    uint32 const now = uint32(GameTime::GetGameTimeMS().count());
    LfgTeleportRetry& retry = lfgTeleportRetry[low];
    if (retry.firstSeenMs == 0)
    {
        retry.firstSeenMs = now;
        retry.nextAtMs = now + RETRY_MS; // the group's own teleport is still on its way
    }
    if (bot->GetMapId() == uint32(dungeon->map))
    {
        retry.arrived = true; // whatever takes it out later (following a leader, a hub trip) is not this code's business
        return;
    }
    if (retry.arrived || now - retry.firstSeenMs > WINDOW_MS || retry.tries >= MAX_TRIES || bot->IsBeingTeleported() || now < retry.nextAtMs)
        return;
    retry.nextAtMs = now + RETRY_MS;
    ++retry.tries;

    LOG_INFO("module.coa-playerbots.lfgfill",
        "BotLfgFill: bot '{}' is in an LFG group for dungeon {} (map {}) but on map {}; teleport retry {} (alive {}, combat {}, falling {}, flying {}, mounted {}).",
        bot->GetName(), dungeon->id, dungeon->map, bot->GetMapId(), uint32(retry.tries), bot->IsAlive(), bot->IsInCombat(), bot->IsFalling(),
        bot->IsFlying(), bot->IsMounted());
    if (bot->IsMounted())
        bot->Dismount();
    // A bot has no client to report that it landed, so a "falling" flag left over from a flight or a knock-back stays up for good, and LFGMgr
    // refuses to teleport a falling player (LFG_TELEPORTERROR_FALLING). The bot is about to leave this spot anyway.
    if (bot->IsFalling())
        bot->RemoveUnitMovementFlag(MOVEMENTFLAG_FALLING | MOVEMENTFLAG_FALLING_FAR);
    sLFGMgr->TeleportPlayer(bot, false);
}

void ProcessGroupRoleChecks()
{
    for (Player* bot : sBotMgr->GetOnlineBots())
    {
        if (!bot->GetGroup())
            continue;

        // A dungeon-finder run is over once its group is finished (or, for a run whose last boss
        // never fired FinishDungeon, once no real player is left in it), but the core keeps that
        // group and its companions in place: the membership is only dropped when somebody leaves
        // it, and a companion has no client to press "leave party". Queue that real leave here;
        // BotMgr's drain removes it from the group (LFGScripts teleports it out of the instance)
        // and recycles a fill companion immediately.
        if (sBotMgr->PoolRecyclingEnabled() && sBotMgr->IsLfgFillGroupOver(bot->GetGroup()))
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                "BotLfgFill: bot '{}' is left in a finished dungeon-finder group; handing it back to the pool.", bot->GetName());
            sBotMgr->QueueBotGroupLeave(bot->GetGUID());
            continue;
        }

        if (bot->IsBeingTeleportedNear() || bot->IsBeingTeleportedFar())
            sBotMgr->QueueTeleportAck(bot->GetSession());

        if (Group* lfgGroup = bot->GetGroup(); lfgGroup && lfgGroup->isLFGGroup() && sLFGMgr->GetState(lfgGroup->GetGUID()) == lfg::LFG_STATE_DUNGEON)
            RetryLfgTeleport(bot, lfgGroup);
        else if (!lfgTeleportRetry.empty())
            lfgTeleportRetry.erase(bot->GetGUID().GetCounter());

        ObjectGuid::LowType lowGuid = bot->GetGUID().GetCounter();
        ObjectGuid groupGuid = bot->GetGroup()->GetGUID();
        lfg::LfgState groupState = sLFGMgr->GetState(groupGuid);
        lfg::LfgState state = sLFGMgr->GetState(bot->GetGUID());

        if (groupState == lfg::LFG_STATE_ROLECHECK)
        {
            RoleCheckWatch& watch = roleCheckWatches[groupGuid];
            // Member slots keep offline members, so a member that dropped mid-check still shows up as unanswered.
            for (Group::MemberSlot const& slot : bot->GetGroup()->GetMemberSlots())
                watch.members.insert(slot.guid.GetCounter());
        }
        else
        {
            std::unordered_map<ObjectGuid, RoleCheckWatch>::iterator watchIt = roleCheckWatches.find(groupGuid);
            if (watchIt != roleCheckWatches.end())
            {
                // Only a check that fell back to "no queue" timed out or was aborted; a finished one moves the group on.
                if (groupState == lfg::LFG_STATE_NONE && watchIt->second.answered.size() < watchIt->second.members.size())
                    LOG_WARN("lfg", "BotLfgFill: role check for group {} ended without an answer from {} of {} members (answered {}): {}",
                        groupGuid.ToString(), watchIt->second.members.size() - watchIt->second.answered.size(),
                        watchIt->second.members.size(), watchIt->second.answered.size(), FormatMissingRoleCheckMembers(watchIt->second));
                roleCheckWatches.erase(watchIt);
            }
        }

        if (state == lfg::LFG_STATE_PROPOSAL)
        {
            if (proposalAccepted.count(lowGuid))
                continue;
            uint32 proposalId = sLFGMgr->GetProposalIdForPlayer(bot->GetGUID());
            if (proposalId)
            {
                sLFGMgr->UpdateProposal(proposalId, bot->GetGUID(), true);
                proposalAccepted.insert(lowGuid);
                LOG_INFO("module.coa-playerbots.lfgfill", "BotLfgFill: bot '{}' (grouped) accepted LFG proposal {}.",
                    bot->GetName(), proposalId);
            }
            continue;
        }
        proposalAccepted.erase(lowGuid);

        if (state != lfg::LFG_STATE_ROLECHECK)
        {
            roleCheckAnswered.erase(lowGuid);
            continue;
        }
        if (roleCheckAnswered.count(lowGuid))
            continue;

        uint8 roleBit = RoleBitFor(bot);
        WorldPacket packet;
        packet << roleBit;
        bot->GetSession()->HandleLfgSetRolesOpcode(packet);
        roleCheckAnswered.insert(lowGuid);
        if (std::unordered_map<ObjectGuid, RoleCheckWatch>::iterator watchIt = roleCheckWatches.find(groupGuid); watchIt != roleCheckWatches.end())
            watchIt->second.answered.insert(lowGuid);

        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotLfgFill: bot '{}' answered group LFG role check as role {}.",
            bot->GetName(), roleBit);
    }
}

void CleanupOperation(uint64 opId)
{
    auto it = activeOperations.find(opId);
    if (it == activeOperations.end())
        return;

    it->second.state = LfgFillOperationState::CANCELLED;

    // 1. Remove queued bots from LFG and from queuedBots
    for (ObjectGuid::LowType lowGuid : it->second.queuedBotGuids)
    {
        ObjectGuid guid = ObjectGuid::Create<HighGuid::Player>(lowGuid);
        if (sLFGMgr->GetState(guid) == lfg::LFG_STATE_QUEUED)
        {
            sLFGMgr->LeaveLfg(guid);
        }
        queuedBots.erase(std::remove(queuedBots.begin(), queuedBots.end(), lowGuid), queuedBots.end());
    }

    // 2. Remove any pending logins for this operation so delayed bots do not join after cleanup
    pendingLogins.erase(std::remove_if(pendingLogins.begin(), pendingLogins.end(),
        [opId](PendingLfgBotJoin const& p) { return p.opId == opId; }), pendingLogins.end());

    initiatorToOpId.erase(it->second.initiator);
    activeOperations.erase(it);
}

void ProcessOperationsTimeout(uint32 diff)
{
    constexpr uint32 OPERATION_TIMEOUT_MS = 60000;
    std::vector<uint64> toCleanup;
    for (auto& [id, op] : activeOperations)
    {
        op.ageMs += diff;
        // Check if initiator is still in queue
        if (sLFGMgr->GetState(op.initiator) == lfg::LFG_STATE_NONE || op.ageMs > OPERATION_TIMEOUT_MS)
        {
            toCleanup.push_back(id);
        }
    }
    for (uint64 id : toCleanup)
        CleanupOperation(id);
}

class coa_lfg_fill_playerscript : public PlayerScript
{
public:
    coa_lfg_fill_playerscript() : PlayerScript("coa_lfg_fill_playerscript", { PLAYERHOOK_CAN_JOIN_LFG, PLAYERHOOK_ON_LOGOUT }) { }

    void OnPlayerLogout(Player* player) override
    {
        if (!player)
            return;
        auto it = initiatorToOpId.find(player->GetGUID());
        if (it != initiatorToOpId.end())
        {
            CleanupOperation(it->second);
        }
        pendingPlayerFills.erase(std::remove_if(pendingPlayerFills.begin(), pendingPlayerFills.end(),
            [player](PendingPlayerFill const& p) { return p.player == player->GetGUID(); }), pendingPlayerFills.end());
    }

    bool OnPlayerCanJoinLfg(Player* player, uint8 roles, std::set<uint32>& dungeons, std::string const& /*comment*/) override
    {
        if (filling || dungeons.empty() || !sBotMgr->BotsEnabled() || !sConfigMgr->GetOption<bool>("CoaBots.LfgFill.Enable", true))
            return true;

        LFGDungeonEntry const* firstDungeon = sLFGDungeonStore.LookupEntry(*dungeons.begin());
        if (!firstDungeon || firstDungeon->TypeID == lfg::LFG_TYPE_RAID)
            return true; // Raids out of scope

        // Companion joins never schedule a top-up for themselves. The policy gate below is only ever
        // satisfied for a companion's own fill, so a real player skips it entirely: the module's
        // queue policy stays MATCHMAKING, and the player is topped up by ProcessPlayerFills instead.
        if (player->GetSession() && player->GetSession()->IsBot())
            return true;

        if (sConfigMgr->GetOption<bool>("CoaBots.LfgFill.PlayerQueue.Enable", false))
        {
            pendingPlayerFills.erase(std::remove_if(pendingPlayerFills.begin(), pendingPlayerFills.end(),
                [player](PendingPlayerFill const& p) { return p.player == player->GetGUID(); }), pendingPlayerFills.end());
            pendingPlayerFills.push_back({ player->GetGUID(), roles,
                lfg::LfgDungeonSet(dungeons.begin(), dungeons.end()), 0 });
            LOG_INFO("module.coa-playerbots.lfgfill",
                "BotLfgFill: player '{}' queued (role {}, {} dungeon(s)); companion top-up scheduled after {}ms "
                "if no natural match forms.", player->GetName(), uint32(roles), dungeons.size(),
                sConfigMgr->GetOption<uint32>("CoaBots.LfgFill.PlayerQueue.WaitMs", 15000));

            // On-demand deployment: tell the player once, right when they queue, that companions
            // are coming after the lazy wait (see CoaBots.Lazy.NotifyText / NotifyWaitSeconds).
            if (sBotMgr->LazyOnDemandMode())
                sBotMgr->NotifyLazyWait(player, "lfg");
        }
        return true;

    }
};

class coa_lfg_fill_worldscript : public WorldScript
{
public:
    coa_lfg_fill_worldscript() : WorldScript("coa_lfg_fill_worldscript", { WORLDHOOK_ON_UPDATE }) { }

    void OnUpdate(uint32 diff) override
    {
        if (!sBotMgr->BotsEnabled() || !sConfigMgr->GetOption<bool>("CoaBots.LfgFill.Enable", true))
        {
            if (!pendingLogins.empty() || !queuedBots.empty() || !activeOperations.empty() || !pendingPlayerFills.empty())
            {
                pendingLogins.clear();
                queuedBots.clear();
                activeOperations.clear();
                initiatorToOpId.clear();
                pendingPlayerFills.clear();
            }
            return;
        }

        ProcessPendingLogins(diff);
        ProcessPlayerFills(diff);
        ProcessQueuedBots();
        ProcessGroupRoleChecks();
        ProcessOperationsTimeout(diff);
    }
};

class coa_lfg_fill_playerbot_script : public PlayerbotScript
{
public:
    coa_lfg_fill_playerbot_script() : PlayerbotScript("coa_lfg_fill_playerbot_script") { }

    // A proposal made up only of companions would send bots into a dungeon on their own and waste the
    // slots a real player is waiting for. LFGQueue asks this hook before adding the proposal, and a
    // false answer rejects it (ScriptMgr inverts the script's own bool).
    bool OnPlayerbotCheckLFGQueue(lfg::Lfg5Guids const& guidsList) override
    {
        if (!sBotMgr->BotsEnabled() || !sConfigMgr->GetOption<bool>("CoaBots.LfgFill.Enable", true))
            return true;

        uint32 companions = 0;
        uint32 players = 0;
        for (ObjectGuid const& guid : guidsList.guids)
        {
            if (!guid)
                continue;

            Player* player = ObjectAccessor::FindConnectedPlayer(guid);
            if (player && player->GetSession() && player->GetSession()->IsBot())
                ++companions;
            else
                ++players;
        }

        if (companions && !players)
        {
            LOG_INFO("module.coa-playerbots.lfgfill",
                "BotLfgFill: rejecting an all-companion dungeon-finder proposal ({} companions, no real player).",
                companions);
            return false;
        }
        return true;
    }
};

class coa_lfg_fill_globalscript : public GlobalScript
{
public:
    coa_lfg_fill_globalscript() : GlobalScript("coa_lfg_fill_globalscript") { }

    bool HasLfgAutoFillProvider() const override
    {
        return sBotMgr->BotsEnabled() && sConfigMgr->GetOption<bool>("CoaBots.LfgFill.Enable", true);
    }

    // A filler bot must queue for a real five-player match with the person it was called for. The queue policy comes from each character's
    // saved dungeon-finder mode, and almost every bot holds the old default (matchmaking), which scaling turns into "current party": the
    // filler then formed a one-player proposal of its own, accepted it and walked into a dungeon alone while the player kept waiting.
    void OnResolveLfgQueuePolicy(ObjectGuid const& guid, lfg::LfgQueuePolicy& policy) override
    {
        if (!filling || guid.IsGroup())
            return;
        policy.compositionMode = lfg::LfgCompositionMode::BOT_FILL;
        policy.bypassMatchmaking = false;
        policy.requireStandardRoles = true;
        policy.minPlayers = 5;
        policy.targetPlayers = 5;
    }
};
}

void AddSC_coa_bot_lfg_fill_script()
{
    new coa_lfg_fill_playerscript();
    new coa_lfg_fill_worldscript();
    new coa_lfg_fill_playerbot_script();
    new coa_lfg_fill_globalscript();
}

namespace BotLfgFill
{
void WatchForProposal(Player* bot)
{
    queuedBots.push_back(bot->GetGUID().GetCounter());
}

RoleAssignmentResult SolvePartyRoles(std::vector<RealMemberRole> const& members)
{
    RoleAssignmentResult result;
    if (members.empty())
        return result;

    if (members.size() >= 5)
    {
        // Full party - no bots needed under any circumstances
        return result;
    }

    size_t const N = members.size();

    // Backtracking solver to find a valid assignment of real members to roles (1 Tank, 1 Healer, <= 3 DPS)
    // We want to maximize the total number of standard roles filled (Tank + Healer + DPS)
    // Priority for score: Tank (weight 100) + Healer (weight 50) + DPS (weight 1)
    bool bestFound = false;
    int bestScore = -1;
    bool bestTank = false;
    bool bestHealer = false;
    uint32 bestDps = 0;

    // Assignment vector: 0 = unassigned/unused, 1 = Tank, 2 = Healer, 3 = DPS
    std::vector<uint8> currentAssignment(N, 0);

    auto backtrack = [&](auto& self, size_t idx, bool curTank, bool curHealer, uint32 curDps) -> void
    {
        if (idx == N)
        {
            int score = (curTank ? 100 : 0) + (curHealer ? 50 : 0) + int(curDps);
            if (!bestFound || score > bestScore)
            {
                bestScore = score;
                bestTank = curTank;
                bestHealer = curHealer;
                bestDps = curDps;
                bestFound = true;
            }
            return;
        }

        uint8 const availableRoles = members[idx].roles;

        // Try Tank if player can Tank and Tank not yet assigned
        if (!curTank && (availableRoles & lfg::PLAYER_ROLE_TANK))
        {
            currentAssignment[idx] = 1;
            self(self, idx + 1, true, curHealer, curDps);
            currentAssignment[idx] = 0;
        }

        // Try Healer if player can Heal and Healer not yet assigned
        if (!curHealer && (availableRoles & lfg::PLAYER_ROLE_HEALER))
        {
            currentAssignment[idx] = 2;
            self(self, idx + 1, curTank, true, curDps);
            currentAssignment[idx] = 0;
        }

        // Try DPS if player can DPS and DPS < 3
        if (curDps < 3 && (availableRoles & lfg::PLAYER_ROLE_DAMAGE))
        {
            currentAssignment[idx] = 3;
            self(self, idx + 1, curTank, curHealer, curDps + 1);
            currentAssignment[idx] = 0;
        }

        // Also allow unassigned branch if a member cannot satisfy anything (e.g. invalid role mask)
        // or to allow exploring other branches
        self(self, idx + 1, curTank, curHealer, curDps);
    };

    backtrack(backtrack, 0, false, false, 0);

    result.hasTank = bestTank;
    result.hasHealer = bestHealer;
    result.realDpsCount = bestDps;

    // Total bot slots available: capped strictly to 5 - realMembers
    uint32 const availableBotSlots = (N >= 5) ? 0 : static_cast<uint32>(5 - N);
    uint32 remainingSlots = availableBotSlots;

    // Fill missing roles in strict order: Tank > Healer > DPS
    if (!result.hasTank && remainingSlots > 0)
    {
        result.tankBotsNeeded = 1;
        --remainingSlots;
    }

    if (!result.hasHealer && remainingSlots > 0)
    {
        result.healerBotsNeeded = 1;
        --remainingSlots;
    }

    // Remaining slots filled by DPS bots up to 3 DPS total in group
    uint32 const missingDps = (result.realDpsCount >= 3) ? 0 : (3 - result.realDpsCount);
    result.dpsBotsNeeded = std::min<uint32>(remainingSlots, missingDps);

    return result;
}
}
