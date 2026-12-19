/*
 * mod-coa-playerbots
 *
 * Tactical Battleground AI for CoA Companions.
 * Implements objective-driven behaviors, base capturing, flag running,
 * proactive PvP target acquisition, and travel mounting for Eye of the Storm,
 * Warsong Gulch, Arathi Basin, and generic battlegrounds/arenas.
 */

#include "BotBattlegroundAI.h"
#include "BotAI.h"
#include "BgStageProgress.h"
#include "BotBattlegroundRoutes.h"
#include "BotSpecStats.h"
#include "BotMovement.h"
#include "Battleground.h"
#include "BattlegroundAB.h"
#include "BattlegroundEY.h"
#include "BattlegroundWS.h"
#include "CellImpl.h"
#include "GridNotifiers.h"
#include <algorithm>
#include <cmath>
#include "GridNotifiersImpl.h"
#include "GameObject.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Opcodes.h"
#include "WorldSession.h"
#include "WorldPacket.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Config.h"
#include "Log.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace
{
struct StagingGoal
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    ObjectGuid barrier;
};

struct BotBGState
{
    uint32 leaveTimerMs = 0;
    uint32 targetObjectiveNode = 0;
    uint32 objectiveSwitchCooldownMs = 0;
    uint32 scanCooldownMs = 0;
    uint32 engageHoldMs = 0;        // stays in combat mode for a moment after the last enemy was seen
    uint32 buffCooldownMs = 0;      // no buff detours while this runs
    int8 assignedNode = -1;         // objective this bot is counted on (spreads the team over the nodes)
    uint32 assignedInstance = 0;
    uint8 assignedTeam = 0;
    bool defender = false;          // holds a node its team already owns
    std::string lastLogged;
    uint32 snapshotMs = 0;
    uint32 goalLogMs = 30000;       // logs the first objective attempt immediately, then at most one line per 30 s
    uint32 flagTraceMs = 0;         // WSG: one distance trace per bot per 30 s while the enemy flag stands at its base
    int32 routeIndex = -1;          // waypoint of a long march (Alterac Valley road)
    int8 rushLoggedNode = -1;       // last node whose final-approach exemption was logged once
    int16 lastLoggedDispatch = -1;  // handler the gates last let through, logged once per change
    uint32 goalWaitedMs = 0;        // WSG: one far-approach attribution line per bot per 30 s
    uint32 doorBlockedMs = 0;       // WSG: one blocked-door line per bot per 30 s, with the nudge already tried
    uint32 targetLegMs = 0;         // WSG: one target-leg line per bot per 30 s, so the door leg and the target leg are countable
    BgStageProgress::Tracker stageProgress; // WSG: no-progress watch on the current flag-room stage, re-anchored on every leg switch
    uint8 wsgLeg = 0;               // WSG: ramp -> floor -> target, kept per bot so the stage is logged and never re-entered backwards
    uint32 wsgInstance = 0;         // WSG: instance the lane belongs to; assignedInstance is the basin node's, not this lane's
    float doorNudge = 0.0f;         // lateral offset tried when the walk from the door to the flag keeps failing
    std::string preGateReason;      // why the last Update() left before reaching an objective handler, so "no objective at all" is printable
    uint32 preGateMs = 0;           // throttle for the pre-gate line: a reason change logs at once, a steady one once a minute
    uint32 pickupTraceAt = 0;       // last pickup attempt line in ms; an attempt that fails silently is what a whole match hides
    uint32 handlerCallAt = 0;       // last direct handler call in ms, so a failing click is re-asked at most once per two seconds
    bool carrierFinalLegLogged = false; // WSG: the carrier's last-stretch line logs once per carrier stint, not every tick
    uint32 huntCheckMs = 0;         // WSG: throttle for the hunt attribution line that separates a relation gate from an acquisition gate
    bool huntAcquireGranted = false; // WSG: the 12 yd carrier exemption passed this tick, so the hunt-check line reports the real allowance
    uint32 prepInstance = 0;        // battleground instance whose preparation staging the fields below describe
    bool prepHasGoal = false;       // a reachable spot behind the team's gate was found this preparation
    StagingGoal prepGoal;           // where the bot waits for the gates to open and mounts up
    uint32 prepRetryAt = 0;         // next ms at which a refused walk retries the staging search
    uint32 prepFailures = 0;        // consecutive navigation refusals toward the current staging spot
};

static std::unordered_map<ObjectGuid, BotBGState> s_bgStates;

// (battleground instance, team, node) -> bots sent there, and the bot that stays to hold it. Without these every bot of a team
// picked the same "next unowned base" and left a captured base the moment it was won.
using NodeKey = std::tuple<uint32, uint8, uint8>;
static std::map<NodeKey, uint16> s_nodeCount;
static std::map<NodeKey, ObjectGuid> s_nodeDefender;

void ReleaseAssignment(Player* bot, BotBGState& state)
{
    if (state.assignedNode < 0)
        return;
    NodeKey const key(state.assignedInstance, state.assignedTeam, uint8(state.assignedNode));
    if (auto it = s_nodeCount.find(key); it != s_nodeCount.end() && it->second > 0)
        --it->second;
    if (auto it = s_nodeDefender.find(key); it != s_nodeDefender.end() && it->second == bot->GetGUID())
        s_nodeDefender.erase(it);
    state.assignedNode = -1;
    state.defender = false;
}

void AssignNode(Player* bot, BotBGState& state, Battleground* bg, uint8 node)
{
    if (state.assignedNode == int8(node) && state.assignedInstance == bg->GetInstanceID())
        return;
    ReleaseAssignment(bot, state);
    state.assignedNode = int8(node);
    state.assignedInstance = bg->GetInstanceID();
    state.assignedTeam = uint8(bot->GetTeamId());
    ++s_nodeCount[NodeKey(state.assignedInstance, state.assignedTeam, node)];
}

uint16 NodeLoad(Battleground* bg, TeamId team, uint8 node, BotBGState const& self)
{
    auto it = s_nodeCount.find(NodeKey(bg->GetInstanceID(), uint8(team), node));
    uint16 count = it == s_nodeCount.end() ? 0 : it->second;
    if (self.assignedNode == int8(node) && self.assignedInstance == bg->GetInstanceID() && count > 0)
        --count; // do not count myself against my own node
    return count;
}

bool NodeHasDefender(Battleground* bg, TeamId team, uint8 node, Player* self)
{
    auto it = s_nodeDefender.find(NodeKey(bg->GetInstanceID(), uint8(team), node));
    if (it == s_nodeDefender.end() || it->second == self->GetGUID())
        return false;
    Player* holder = ObjectAccessor::FindPlayer(it->second);
    return holder && holder->IsAlive() && holder->GetBattleground() == bg;
}

// One implementation of "which base is this bot's job", called by Update() before the gates and by HandleArathiBasin() after them.
// Two copies of this scoring is how the guard and the handler it guards drifted apart once already.
bool SelectNode(Player* bot, BotBGState& state, BattlegroundAB* bg)
{
    TeamId const myTeam = bot->GetTeamId();
    BotRole const role = BotAI::GetRole(bot->GetGUID());

    // Score every base: distance, how many of the team are already sent there, and whether it is ours. Unowned and enemy bases are
    // taken first, but a base the team owns that nobody holds goes to a tank or healer so a won base is not left empty.
    int best = -1;
    float bestScore = 1.0e9f;
    for (uint8 candidate = 0; candidate < BG_AB_DYNAMIC_NODES_COUNT; ++candidate)
    {
        TeamId owner = bg->GetCapturePointInfo(candidate)._ownerTeamId;
        float score = bot->GetDistance2d(BG_AB_NodePositions[candidate][0], BG_AB_NodePositions[candidate][1]);
        score += 140.0f * NodeLoad(bg, myTeam, candidate, state);
        if (owner == myTeam)
        {
            bool const held = NodeHasDefender(bg, myTeam, candidate, bot);
            if (held)
                score += 500.0f;
            else if (role == BotRole::Tank || role == BotRole::Healer)
                score -= 90.0f; // wants a defender
            else
                score += 300.0f;
        }
        else if (owner != TEAM_NEUTRAL)
        {
            score -= 40.0f;
        }
        if (score < bestScore)
        {
            bestScore = score;
            best = candidate;
        }
    }
    if (best < 0)
        return false;
    state.targetObjectiveNode = uint32(best);
    AssignNode(bot, state, bg, uint8(best));
    return true;
}

// CoaBots.BattlegroundAI.Log = 1 prints one line whenever a bot changes what it is doing (fight / objective / defender), for
// watching a match without a debugger. Off by default.
bool BgLogEnabled()
{
    static int cached = -1;
    if (cached < 0)
        cached = sConfigMgr->GetOption<bool>("CoaBots.BattlegroundAI.Log", false) ? 1 : 0;
    return cached == 1;
}

void BgLog(Player* bot, BotBGState& state, char const* what)
{
    if (!BgLogEnabled() || state.lastLogged == what)
        return;
    state.lastLogged = what;
    LOG_INFO("module.coa-playerbots.bg", "BG bot {} (class {} role {}) {}", bot->GetName(), uint32(bot->getClass()),
        uint32(BotAI::GetRole(bot->GetGUID())), what);
}

// Distance from the bot to the base it was assigned, or 0 when its objective is a flag rather than a base.
float NodeDistance(Player* bot, BotBGState const& state)
{
    if (state.assignedNode < 0 || state.assignedNode >= int8(BG_AB_DYNAMIC_NODES_COUNT))
        return 0.0f;
    uint8 const node = uint8(state.assignedNode);
    return bot->GetDistance2d(BG_AB_NodePositions[node][0], BG_AB_NodePositions[node][1]);
}

// CoaBots.BattlegroundAI.Capture = 0 turns the objective actions off: the bots still walk to the flags, but never take a base or a flag,
// i.e. the behaviour before this switch existed. Default on.
bool BgCaptureEnabled()
{
    // Read on every call so .reload config flips the behaviour of a running battleground, which is what the acceptance run needs: the
    // same build can then take the before and the after side of the comparison without a restart.
    return sConfigMgr->GetOption<bool>("CoaBots.BattlegroundAI.Capture", true);
}

// CoaBots.BattlegroundAI.OpeningSpell = 1 takes Arathi Basin banners by casting "Opening" (21651) instead of calling the click handler.
// The click handler is the default because one click is all a base needs and an 8 s cast is easy to interrupt; the cast stays available
// for A/B comparison and for clients that really use it. Never enable both paths for a case: the click path is the fallback.
bool BgOpeningSpellEnabled()
{
    return sConfigMgr->GetOption<bool>("CoaBots.BattlegroundAI.OpeningSpell", false);
}

// CoaBots.BattlegroundAI.ObjectivePriority = 1 lets a bot that has a base to take or a flag to move walk there instead of chasing the
// first enemy within 30 yards, which is what held the measured match at 0:0 with every bot 75 to 162 yards from the nearest base. It
// still answers whoever attacks it and whoever stands within 12 yards, so it does not stand in a base being hit; = 0 restores the old
// acquisition radius for A/B comparison.
bool BgObjectivePriorityEnabled()
{
    return sConfigMgr->GetOption<bool>("CoaBots.BattlegroundAI.ObjectivePriority", true);
}

// One structured line per bot per 30 s at each step of an objective: which battleground, which node, what step of the action it got to,
// whether that worked and how far away it stands. This is what answers "did it not get there, did it never start, or did it get there and
// fail to click" without a debugger.
void BgGoalLog(Player* bot, BotBGState& state, uint32 diff, char const* bgName, int node, char const* step, bool ok, float yd,
    bool force = false)
{
    if (!BgLogEnabled())
        return;
    if (!force)
    {
        state.goalLogMs += diff;
        if (state.goalLogMs < 30000)
            return;
        state.goalLogMs = 0;
    }
    uint32 const inst = bot->GetBattleground() ? bot->GetBattleground()->GetInstanceID() : 0;
    LOG_INFO("module.coa-playerbots.bg", "BG goal bot {} bg {} node {} inst={} step {} ok {} dist {:.1f} team {} mounted {} moving {} spell {}",
        bot->GetName(), bgName, node, inst, step, ok ? 1 : 0, yd, uint32(bot->GetTeamId()), bot->IsMounted() ? 1 : 0,
        bot->isMoving() ? 1 : 0, bot->IsNonMeleeSpellCast(false) ? 1 : 0);
}

// Why an objective is not moving. One field carries every reason an objective line can stall, named why= so a later reader never has to guess
// which of two similar fields applies: why=blocked-by-victim / why=blocked-by-combat here, why=far-from-flag in the flag-room approach below.
// This is a permanent observation field, not a leftover: a match in which every bot was gated out of the objective handler produced exactly the
// same log as a match in which the bots had no base to go to, and that ambiguity cost a whole acceptance round. Same 30 s throttle.
// Success events must NOT go through BgGoalLog: its 30 s per-bot throttle exists to keep approach noise cheap, while a capture or pickup happens
// once per match at most, so the throttle could only ever hide the lines that prove the objective worked (a 1:0 score next to
// `picked-up-enemy-flag 0` in the log was exactly that). Use BgSuccessLog for them.
void BgSuccessLog(Player* bot, char const* bgName, int node, char const* step, float yd)
{
    if (!BgLogEnabled())
        return;
    uint32 const inst = bot->GetBattleground() ? bot->GetBattleground()->GetInstanceID() : 0;
    LOG_INFO("module.coa-playerbots.bg", "BG success bot {} bg {} node {} inst={} step {} dist {:.1f} team {} mounted {} moving {} spell {}",
        bot->GetName(), bgName, node, inst, step, yd, uint32(bot->GetTeamId()), bot->IsMounted() ? 1 : 0, bot->isMoving() ? 1 : 0,
        bot->IsNonMeleeSpellCast(false) ? 1 : 0);
}

void BgGoalBlocked(Player* bot, BotBGState& state, uint32 diff, Battleground* bg, char const* blockedBy)
{
    if (!BgLogEnabled())
        return;

    char why[64] = {};
    std::snprintf(why, sizeof(why), "why=blocked-by-%s", blockedBy);
    char const* bgName = bg->GetCreditTypeID() == BATTLEGROUND_AB ? "AB" : "BG";
    state.goalLogMs += diff;
    if (state.goalLogMs < 30000)
        return;
    state.goalLogMs = 0;
    LOG_INFO("module.coa-playerbots.bg",
        "BG goal bot {} bg {} node {} step goal-waited {} ok 0 dist-to-flag {:.1f} victim {} team {} mounted {} moving {}",
        bot->GetName(), bgName, int(state.assignedNode), why, NodeDistance(bot, state),
        bot->GetVictim() ? bot->GetVictim()->GetName() : "-", uint32(bot->GetTeamId()), bot->IsMounted() ? 1 : 0,
        bot->isMoving() ? 1 : 0);
}

// Why this Update() left before any objective handler ran. Every gate above the handlers (no battleground, not in progress, an existing victim,
// a fight worth taking, an unsupported battleground type) used to return without a line, so a match in which the handlers never ran at all was
// indistinguishable from a match in which they ran and failed: a measured 185 s window with 22 bots in the instance produced zero objective
// lines and this line was the missing half. One line per reason change, then once a minute while the reason holds.
void BgPreGate(Player* bot, BotBGState& state, uint32 diff, char const* why, Battleground* bg)
{
    if (!BgLogEnabled())
        return;

    state.preGateMs += diff;
    if (state.preGateReason == why && state.preGateMs < 60000)
        return;
    state.preGateReason = why;
    state.preGateMs = 0;
    LOG_INFO("module.coa-playerbots.bg",
        "BG goal bot {} bg {} node {} inst={} step pre-gate why={} victim {} moving {} mounted {} dist {:.1f}",
        bot->GetName(), bg ? (bg->GetCreditTypeID() == BATTLEGROUND_AB ? "AB" : "BG") : "-", int(state.assignedNode),
        bg ? bg->GetInstanceID() : 0, why, bot->GetVictim() ? bot->GetVictim()->GetName() : "-", bot->isMoving() ? 1 : 0,
        bot->IsMounted() ? 1 : 0, NodeDistance(bot, state));
}

uint32 GetRacialGroundMount(Player* bot)
{
    switch (bot->getRace())
    {
        case RACE_HUMAN:         return 470;   // Pinto Horse
        case RACE_ORC:           return 6653;  // Brown Wolf
        case RACE_DWARF:         return 6898;  // Brown Ram
        case RACE_NIGHTELF:      return 8394;  // Striped Frostsaber
        case RACE_UNDEAD_PLAYER: return 64977; // Black Skeletal Horse
        case RACE_TAUREN:        return 18989; // Gray Kodo
        case RACE_GNOME:         return 10969; // Blue Mechanostrider
        case RACE_TROLL:         return 10796; // Turquoise Raptor
        case RACE_BLOODELF:      return 35018; // Red Hawkstrider
        case RACE_DRAENEI:       return 34406; // Brown Elekk
        default:                 return 0;
    }
}

bool SelectStagingGoal(Player* bot, Battleground* bg, StagingGoal& goal)
{
    Position const* home = bg->GetTeamStartPosition(bot->GetBgTeamId());
    if (!home || !std::isfinite(home->GetPositionX()) || !std::isfinite(home->GetPositionY()) || !std::isfinite(home->GetPositionZ()))
        return false;

    TeamId const team = bot->GetBgTeamId();
    std::vector<GameObject*> barriers;
    if (BattlegroundWS* ws = bg->ToBattlegroundWS())
    {
        uint32 const first = team == TEAM_ALLIANCE ? BG_WS_OBJECT_DOOR_A_1 : BG_WS_OBJECT_DOOR_H_1;
        barriers.push_back(ws->GetBGObject(first));
        barriers.push_back(ws->GetBGObject(first + 1));
    }
    else if (BattlegroundAB* ab = bg->ToBattlegroundAB())
        barriers.push_back(ab->GetBGObject(team == TEAM_ALLIANCE ? BG_AB_OBJECT_GATE_A : BG_AB_OBJECT_GATE_H));
    else if (BattlegroundEY* ey = bg->ToBattlegroundEY())
        barriers.push_back(ey->GetBGObject(team == TEAM_ALLIANCE ? BG_EY_OBJECT_DOOR_A : BG_EY_OBJECT_DOOR_H));
    else
        return false;
    barriers.erase(std::remove(barriers.begin(), barriers.end(), nullptr), barriers.end());
    if (barriers.empty())
        return false;

    uint32 slot = 0;
    for (auto const& [guid, member] : bg->GetPlayers())
        if (member && member != bot && member->GetBgTeamId() == team && guid.GetRawValue() < bot->GetGUID().GetRawValue())
            ++slot;

    bool const platform = bot->GetMapId() == MAP_EYE_OF_THE_STORM;
    float const homeX = home->GetPositionX();
    float const homeY = home->GetPositionY();
    float const homeZ = home->GetPositionZ();
    uint32 const rows = slot / 5;
    size_t const preferred = rows % barriers.size();

    for (size_t attempt = 0; attempt < barriers.size(); ++attempt)
    {
        GameObject* barrier = barriers[(preferred + attempt) % barriers.size()];
        float ox = barrier->GetPositionX();
        float oy = barrier->GetPositionY();
        float oz = barrier->GetPositionZ();
        if (platform)
        {
            float const cx = 2174.0f - homeX;
            float const cy = 1569.0f - homeY;
            float const cd = std::hypot(cx, cy);
            if (cd <= 1.0f)
                continue;
            ox = homeX + cx / cd * 3.0f;
            oy = homeY + cy / cd * 3.0f;
            oz = homeZ;
        }
        float const len = std::hypot(homeX - ox, homeY - oy);
        float const dx = len >= 1.0f ? (homeX - ox) / len : 1.0f;
        float const dy = len >= 1.0f ? (homeY - oy) / len : 0.0f;
        float const side = (int(slot % 5) - 2) * (platform ? 1.5f : 2.0f);
        float const back = (platform ? 0.0f : 6.0f) + float(rows) * (platform ? 1.8f : 2.5f);
        float const gx = ox + dx * back - dy * side;
        float const gy = oy + dy * back + dx * side;
        float const gz = oz;
        if (std::hypot(gx - homeX, gy - homeY) > 60.0f || std::fabs(gz - homeZ) > 12.0f)
            continue;
        float pathLength = -1.0f;
        if (BotMovement::QueryDirectPathLength(bot, gx, gy, gz, pathLength) && pathLength <= 0.0f)
            continue;
        goal.x = gx;
        goal.y = gy;
        goal.z = gz;
        goal.barrier = barrier->GetGUID();
        return true;
    }
    return false;
}

void PrepareBattleground(Player* bot, BotBGState& state, Battleground* bg, uint32 diff)
{
    uint32 const now = getMSTime();
    if (state.prepInstance != bg->GetInstanceID())
    {
        state.prepInstance = bg->GetInstanceID();
        state.prepHasGoal = false;
        state.prepGoal = StagingGoal();
        state.prepRetryAt = 0;
        state.prepFailures = 0;
    }

    if (!state.prepHasGoal && (state.prepRetryAt == 0 || int32(now - state.prepRetryAt) >= 0))
    {
        state.prepRetryAt = now + 3000;
        state.prepHasGoal = SelectStagingGoal(bot, bg, state.prepGoal);
        state.prepFailures = 0;
    }
    if (!state.prepHasGoal)
    {
        BgPreGate(bot, state, diff, "preparation-no-staging", bg);
        BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
        return;
    }

    if (bot->IsNonMeleeSpellCast(false))
        return;

    if (!bot->IsMounted() && BotMovement::GetMountState(bot) != MountState::MountCasting
        && BotMovement::CanMount(bot, 0.0f) && BotMovement::SelectMountSpell(bot, false) != 0)
    {
        if (BotMovement::RequestMount(bot, MoveOwner::Battleground, 0.0f, false))
            return;
    }

    float const dist = std::hypot(bot->GetPositionX() - state.prepGoal.x, bot->GetPositionY() - state.prepGoal.y);
    if (dist > 2.0f || std::fabs(bot->GetPositionZ() - state.prepGoal.z) > 4.0f)
    {
        NavStatus const nav = BotMovement::Navigate(bot, MoveOwner::Battleground,
            0xC0A0ull | (uint64(bg->GetInstanceID()) << 32), state.prepGoal.x, state.prepGoal.y, state.prepGoal.z, 1.5f, nullptr, false, false);
        if ((nav == NavStatus::Blocked || nav == NavStatus::Stuck) && ++state.prepFailures >= 3)
        {
            state.prepHasGoal = false;
            state.prepRetryAt = now + 5000;
            state.prepFailures = 0;
            BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
        }
        return;
    }

    state.prepFailures = 0;
    BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
    BgPreGate(bot, state, diff, "preparation-staged", bg);
}
}

void BotBattlegroundAI::Forget(ObjectGuid botGuid)
{
    auto it = s_bgStates.find(botGuid);
    if (it == s_bgStates.end())
        return;
    // the assignment tables are keyed by guid, so release through a lookup that only needs the guid
    BotBGState& state = it->second;
    if (state.assignedNode >= 0)
    {
        NodeKey const key(state.assignedInstance, state.assignedTeam, uint8(state.assignedNode));
        if (auto count = s_nodeCount.find(key); count != s_nodeCount.end() && count->second > 0)
            --count->second;
        if (auto def = s_nodeDefender.find(key); def != s_nodeDefender.end() && def->second == botGuid)
            s_nodeDefender.erase(def);
    }
    s_bgStates.erase(it);
}

void BotBattlegroundAI::MoveToPoint(Player* bot, float x, float y, float z)
{
    if (!bot || bot->IsNonMeleeSpellCast(false) || BotMovement::GetMountState(bot) == MountState::MountCasting)
        return;

    float groundZ = z;
    if (!bot->CanFly())
        bot->UpdateAllowedPositionZ(x, y, groundZ);
    if (groundZ <= INVALID_HEIGHT)
        groundZ = z;

    float dist2d = bot->GetDistance2d(x, y);
    if (dist2d > 3.0f)
    {
        // Every bot of a side heads for the same flag, node or graveyard and used to arrive on the very same coordinates, in one
        // clump, again and again (confirmed in the soak test: five bots at identical positions). Far from the goal each bot aims at
        // its own spot a few yards to the side of it, the offset fading out as it gets close; a spot the navigation mesh refuses
        // falls back to the exact goal.
        if (dist2d > 25.0f)
        {
            uint32 const h = bot->GetGUID().GetCounter() * 2654435761u;
            float const angle = float(h % 6283) / 1000.0f;
            float const radius = std::min(9.0f, dist2d * 0.06f) * (0.4f + 0.6f * float((h >> 8) % 100) / 100.0f);
            float const jx = x + std::cos(angle) * radius;
            float const jy = y + std::sin(angle) * radius;
            float jz = groundZ;
            if (!bot->CanFly())
                bot->UpdateAllowedPositionZ(jx, jy, jz);
            if (jz > INVALID_HEIGHT && std::fabs(jz - groundZ) < 6.0f && BotMovement::MoveTo(bot, MoveOwner::Battleground, jx, jy, jz).IsValid())
                return;
        }
        BotMovement::MoveTo(bot, MoveOwner::Battleground, x, y, groundZ);
    }
    else
    {
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Battleground);
    }
}

// Banner bases (Arathi Basin, Alterac Valley, Isle of Conquest) are taken by casting "Opening" (21651) on the banner; a plain
// GameObject::Use() on these goober-type banners does nothing, which is why the bots stood on them for minutes. Mounts and forms are dropped first,
// and the cast is not restarted while the bot is already channelling it. Stock playerbots work the same way.
static bool CaptureBanner(Player* bot, GameObject* banner)
{
    constexpr uint32 SPELL_OPENING_BANNER = 21651;
    if (!bot || !banner || !banner->isSpawned() || banner->GetGoState() != GO_STATE_READY || !bot->CanUseBattlegroundObject(banner))
        return false;
    for (CurrentSpellTypes type : { CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL })
        if (Spell* current = bot->GetCurrentSpell(type))
            if (current->m_spellInfo && current->m_spellInfo->Id == SPELL_OPENING_BANNER)
                return true;
    SpellInfo const* info = sSpellMgr->GetSpellInfo(SPELL_OPENING_BANNER);
    if (!info)
        return false;
    if (bot->IsMounted())
        bot->RemoveAurasByType(SPELL_AURA_MOUNTED);
    if (bot->IsInDisallowedMountForm())
        bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
    if (bot->isMoving())
        bot->StopMoving();
    BotMovement::ForceReleaseOwner(bot, MoveOwner::Battleground);
    Spell* spell = new Spell(bot, info, TRIGGERED_NONE);
    spell->m_targets.SetGOTarget(banner);
    SpellCastResult const result = spell->prepare(&spell->m_targets);
    if (BgLogEnabled())
    {
        static uint32 logged = 0;
        if (logged++ < 80)
            LOG_INFO("module.coa-playerbots.bg", "BG bot {} casts Opening on banner entry {} type {} at {:.1f} yd: result {}", bot->GetName(),
                banner->GetEntry(), uint32(banner->GetGoType()), bot->GetDistance(banner), uint32(result));
    }
    return true;
}

// The objective hand-over itself: give the server the click a player would send. It is idempotent (an owned base, or a base the same
// team already contests, refuses the next click), so it is safe to call every tick while the bot stands on the pole.
// Arathi Basin banners are goobers whose Use() only fires the goober's own spell, so they go straight to the battleground click handler;
// flags go through GameObject::Use(), which dispatches by entry (Warsong/Silverwing flag, Eye of the Storm flags, dropped flags) and
// calls the same handler after the faction and state checks.
static bool ClickBattlegroundObject(Player* bot, Battleground* bg, GameObject* go, char const*& step)
{
    step = "no-object";
    if (!bot || !bg || !go || !go->isSpawned())
        return false;
    step = "go-state";
    if (go->GetGoState() != GO_STATE_READY)
        return false;
    step = "not-usable";
    if (!bot->CanUseBattlegroundObject(go))
        return false;
    step = "out-of-range";
    if (bot->GetDistance(go) > 9.0f) // the click itself demands 10 yd of the object and of the node it belongs to
        return false;
    if (bot->IsMounted())
        bot->RemoveAurasByType(SPELL_AURA_MOUNTED);
    if (bot->IsInDisallowedMountForm())
        bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
    if (bot->isMoving())
        bot->StopMoving();
    BotMovement::ForceReleaseOwner(bot, MoveOwner::Battleground);
    GameObjectTemplate const* info = go->GetGOInfo();
    step = "use";
    if (info && (info->type == GAMEOBJECT_TYPE_FLAGSTAND || info->type == GAMEOBJECT_TYPE_FLAGDROP))
    {
        go->Use(bot);
        return true;
    }
    if (BgOpeningSpellEnabled())
    {
        step = "opening-cast";
        return CaptureBanner(bot, go);
    }
    step = "click-handler";
    bg->EventPlayerClickedOnFlag(bot, go);
    return true;
}

// Scoring a flag (Warsong Gulch, Eye of the Storm) happens when the carrier enters an area trigger. A real client reports that on
// its own; a bot has no client, so the packet is built here.
static void ReportAreaTrigger(Player* bot, uint32 triggerId)
{
    WorldPacket data(CMSG_AREATRIGGER, 4);
    data << uint32(triggerId);
    bot->GetSession()->HandleAreaTriggerOpcode(data);
    if (BgLogEnabled())
    {
        static uint32 logged = 0;
        if (logged++ < 40)
            LOG_INFO("module.coa-playerbots.bg", "BG bot {} reports area trigger {}", bot->GetName(), triggerId);
    }
}

// Long hauls (a battleground is several hundred yards across): goal-directed travel with progress tracking and recovery, so a bot that
// gets wedged on a ramp reports Stuck and the caller can pick another objective instead of pushing at the same wall forever.
static NavStatus Travel(Player* bot, uint64 goalId, float x, float y, float z, float acceptRadius, bool preferWaypoint = false)
{
    if (!bot || bot->IsNonMeleeSpellCast(false) || BotMovement::GetMountState(bot) == MountState::MountCasting)
        return NavStatus::Blocked;
    return BotMovement::Navigate(bot, MoveOwner::Battleground, goalId, x, y, z, acceptRadius, nullptr, true, preferWaypoint);
}

// CoaBots.BattlegroundAI.FlagWaypoint = 0 walks the flag room with the plain straight-line leg again. The corridor waypoint is the default
// because the straight leg into the room was refused by the engine path generator while a corridor point to the same room was reachable
// (probed on 253: floor to flag, 9 polygons, reachesGoal 1), so the refusal was the leg's shape, not the geometry.
static bool BgFlagWaypointEnabled()
{
    return sConfigMgr->GetOption<bool>("CoaBots.BattlegroundAI.FlagWaypoint", true);
}

// Warsong Gulch flag-room entrance waypoints, Alliance side first and Horde side second. The map 1682 mesh shows the entrance is not at
// floor height: probing (1487,1476,352.19) sideways found the mesh descending 358.7 -> 356.8 -> 354.5 -> 353.0 -> 352.4 -> 352.3 as y grows
// from 1476 to 1488, and (1486.8,1478.5,356.8) lands on it with a 0.0 yard gap. A waypoint at floor height under that ramp leaves the bot
// pushing at the wall below it, which is what made the target leg run in place while Travel kept answering "not Blocked". Only the Alliance
// entrance has been probed; on the Horde side the ramp and the floor waypoint are the old door point, so that side stages as before.
Position const BG_WSG_FlagRoomRamp[2] = { Position(1486.8f, 1478.5f, 356.8f, 0.0f), Position(951.0f, 1441.0f, 345.62f, 0.0f) };
Position const BG_WSG_FlagRoomFloor[2] = { Position(1486.0f, 1486.0f, 352.4f, 0.0f), Position(951.0f, 1441.0f, 345.62f, 0.0f) };

// A flag room is entered in stages, and every line names the stage it belongs to: ramp (up the entrance), floor (inside the room below the
// ramp), target (the flag stand itself). The stage is kept per bot so a bot in the middle of the room never walks back out to the ramp, and
// so "which leg is the bot on" is a logged field rather than something to guess from a position.
enum WsgRoomLeg : uint8
{
    WSG_LEG_RAMP = 0,
    WSG_LEG_FLOOR = 1,
    WSG_LEG_TARGET = 2
};

static char const* WsgRoomLegName(uint8 leg)
{
    switch (leg)
    {
        case WSG_LEG_RAMP:
            return "ramp";
        case WSG_LEG_FLOOR:
            return "floor";
        default:
            return "target";
    }
}

// Staged travel into a Warsong Gulch flag room. Each stage writes at most one line per 30 s, a stage that is refused rotates a lateral offset,
// and a stage that is accepted but gains no ground is named as stalled: "not Blocked" is not proof of movement, only a shorter distance is.
static NavStatus TravelIntoFlagRoom(Player* bot, BotBGState& state, Battleground* bg, uint64 goalId, float x, float y, float z,
    float acceptRadius)
{
    Position const target(x, y, z, 0.0f);
    bool const allianceSide = target.GetExactDist2d(&BG_WSG_FlagRoomRamp[0]) <= target.GetExactDist2d(&BG_WSG_FlagRoomRamp[1]);
    Position const& ramp = BG_WSG_FlagRoomRamp[allianceSide ? 0 : 1];
    Position const& floorPoint = BG_WSG_FlagRoomFloor[allianceSide ? 0 : 1];
    float const targetDist = bot->GetExactDist2d(&target);
    uint32 const now = getMSTime();

    // The lane belongs to one instance of one room. assignedInstance is the basin node's instance and is never set on this path, so using it
    // here reset the lane on every call: that is why the ramp and floor legs alternated and why no stall could ever be recorded.
    if (bg && state.wsgInstance != bg->GetInstanceID())
    {
        state.wsgInstance = bg->GetInstanceID();
        state.wsgLeg = WSG_LEG_RAMP;
        state.stageProgress = BgStageProgress::Tracker();
        state.doorNudge = 0.0f;
    }

    if (state.wsgLeg == WSG_LEG_RAMP && bot->GetExactDist2d(&ramp) <= 4.0f)
        state.wsgLeg = WSG_LEG_FLOOR;
    if (state.wsgLeg == WSG_LEG_FLOOR && bot->GetExactDist2d(&floorPoint) <= 4.0f)
        state.wsgLeg = WSG_LEG_TARGET;

    char const* legName = WsgRoomLegName(state.wsgLeg);
    Position const& stage = state.wsgLeg == WSG_LEG_RAMP ? ramp : (state.wsgLeg == WSG_LEG_FLOOR ? floorPoint : target);
    float const stageDist = bot->GetExactDist2d(&stage);
    float const stageRadius = state.wsgLeg == WSG_LEG_TARGET ? acceptRadius : 3.0f;

    if (BgLogEnabled() && targetDist > 25.0f && (!state.goalWaitedMs || getMSTimeDiff(state.goalWaitedMs, now) > 30000))
    {
        state.goalWaitedMs = now;
        LOG_INFO("module.coa-playerbots.bg",
            "BG goal bot {} bg {} node {} step goal-waited leg={} why=far-from-flag dist-to-flag xy {:.1f} dz {:.1f} goal {} stage-dist {:.1f} victim {} team {}",
            bot->GetName(), bg ? bg->GetName() : "", goalId, legName, targetDist, bot->GetPositionZ() - z, goalId, stageDist,
            bot->GetVictim() ? bot->GetVictim()->GetName() : "-", uint32(bot->GetTeamId()));
    }

    NavStatus const status = Travel(bot, goalId, stage.GetPositionX() + state.doorNudge, stage.GetPositionY(), stage.GetPositionZ(),
        stageRadius, BgFlagWaypointEnabled());
    if (status != NavStatus::Blocked)
    {
        if (BgLogEnabled() && (!state.targetLegMs || getMSTimeDiff(state.targetLegMs, now) > 30000))
        {
            state.targetLegMs = now;
            LOG_INFO("module.coa-playerbots.bg",
                "BG goal bot {} bg {} node {} step approach leg={} ok 1 dist-to-flag xy {:.1f} dz {:.1f} goal {} stage-dist {:.1f} nudge {:.1f} victim {}",
                bot->GetName(), bg ? bg->GetName() : "", goalId, legName, targetDist, bot->GetPositionZ() - z, goalId, stageDist,
                state.doorNudge, bot->GetVictim() ? bot->GetVictim()->GetName() : "-");
        }

        // The second shape of a silent stall: the walk is accepted (NavStatus is not Blocked, so the refusal branch below never runs) and the
        // bot nevertheless makes no headway. Progress is measured against the current stage, not the flag, so a bot stuck on the ramp reports on
        // the ramp leg, and the travel status is printed with the stall because "accepted but standing still" and "refused" are different bugs.
        if (BgLogEnabled() && BgStageProgress::Tick(state.stageProgress, state.wsgLeg, stageDist, now, 3000, 1.0f))
        {
            float const nudgeFrom = state.doorNudge;
            state.doorNudge = state.doorNudge >= 4.0f ? -4.0f : 4.0f;
            LOG_INFO("module.coa-playerbots.bg",
                "BG goal bot {} bg {} node {} step leg-stalled leg={} stage-dist {:.1f} dist-to-flag xy {:.1f} dz {:.1f} goal {} nudge-from {:.1f} nudge-to {:.1f} travel {} fail {} strikes {} moving {} mounted {} victim {}",
                bot->GetName(), bg ? bg->GetName() : "", goalId, legName, stageDist, targetDist, bot->GetPositionZ() - z, goalId, nudgeFrom,
                state.doorNudge, NavStatusName(status), NavFailureKindName(BotMovement::LastFailureKind(bot)), uint32(BotMovement::NoPathStrikes(bot)),
                bot->isMoving() ? 1 : 0, bot->IsMounted() ? 1 : 0,
                bot->GetVictim() ? bot->GetVictim()->GetName() : "-");
        }

        return status;
    }

    if (BgLogEnabled() && (!state.doorBlockedMs || getMSTimeDiff(state.doorBlockedMs, now) > 30000))
    {
        state.doorBlockedMs = now;
        LOG_INFO("module.coa-playerbots.bg",
            "BG goal bot {} bg {} node {} step leg-blocked leg={} why=blocked-by-no-path stage ({:.1f} {:.1f} {:.1f}) stage-dist {:.1f} dist-to-flag xy {:.1f} nudge {:.1f} travel {} fail {} strikes {} moving {} mounted {} victim {}",
            bot->GetName(), bg ? bg->GetName() : "", goalId, legName, stage.GetPositionX(), stage.GetPositionY(), stage.GetPositionZ(),
            stageDist, targetDist, state.doorNudge, NavStatusName(status), NavFailureKindName(BotMovement::LastFailureKind(bot)),
            uint32(BotMovement::NoPathStrikes(bot)), bot->isMoving() ? 1 : 0, bot->IsMounted() ? 1 : 0,
            bot->GetVictim() ? bot->GetVictim()->GetName() : "-");
        state.doorNudge = state.doorNudge == 0.0f ? 4.0f : 0.0f;
    }

    return status;
}

bool BotBattlegroundAI::TryMountForTravel(Player* bot)
{
    return BotMovement::RequestMount(bot, MoveOwner::Battleground);
}

bool BotBattlegroundAI::TryInteractWithBGObject(Player* bot, GameObject* go, uint32* lastTraceAt, char const* purpose)
{
    if (!bot || !go)
        return false;

    Battleground* bg = bot->GetBattleground();
    TeamId const myTeam = bot->GetTeamId();
    TeamId const enemyTeam = (myTeam == TEAM_ALLIANCE) ? TEAM_HORDE : TEAM_ALLIANCE;
    float const dist3d = bot->GetDistance(go);
    float const dist2d = bot->GetDistance2d(go->GetPositionX(), go->GetPositionY());
    float dz = bot->GetPositionZ() - go->GetPositionZ();
    if (dz < 0.0f)
        dz = -dz;
    bool const spawned = go->isSpawned();
    bool const canUse = spawned && bot->CanUseBattlegroundObject(go);
    // The flag state is a Warsong (or Eye of the Storm) property; other battlegrounds print 999 and only the distances matter there.
    uint32 flagMy = 999u;
    uint32 flagEnemy = 999u;
    if (BattlegroundWS* wsb = dynamic_cast<BattlegroundWS*>(bg))
    {
        flagMy = uint32(wsb->GetFlagState(myTeam));
        flagEnemy = uint32(wsb->GetFlagState(enemyTeam));
    }

    // One line per attempt with the field that refused it. Before this, four early returns answered `false` with nothing in the log, so a
    // bot standing on the enemy flag stand for a whole match could report `picked-up-enemy-flag 0` and no explanation at all.
    auto const trace = [&](char const* outcome, char const* why)
    {
        if (!BgLogEnabled())
            return;
        uint32 const now = getMSTime();
        if (lastTraceAt)
        {
            if (*lastTraceAt && getMSTimeDiff(*lastTraceAt, now) < 2000)
                return;
            *lastTraceAt = now;
        }
        LOG_INFO("module.coa-playerbots.bg",
            "BG object attempt bot {} purpose {} entry {} type {} outcome {} why {} dist3d {:.1f} dist2d {:.1f} dz {:.1f} spawned {} gostate {} "
            "flagState my {} enemy {} canUse {} mounted {}",
            bot->GetName(), purpose ? purpose : "-", go->GetEntry(), uint32(go->GetGoType()), outcome, why, dist3d, dist2d, dz, spawned ? 1 : 0,
            uint32(go->GetGoState()), flagMy, flagEnemy, canUse ? 1 : 0, bot->IsMounted() ? 1 : 0);
    };

    if (!spawned)
    {
        trace("refused", "not-spawned");
        return false;
    }
    if (dist3d > 10.0f)
    {
        trace("refused", "dist3d-gate");
        return false;
    }
    if (!canUse)
    {
        trace("refused", "can-use-false");
        return false;
    }

    if (bot->IsMounted())
        BotMovement::RequestDismount(bot, MoveOwner::Battleground, DismountReason::ActionForbidden);

    trace("use", "dispatched");
    go->Use(bot);
    return true;
}

Unit* BotBattlegroundAI::FindHostilePvPTarget(Player* bot, float maxRange)
{
    if (!bot || !bot->IsInWorld() || !bot->IsAlive())
        return nullptr;

    Battleground* bg = bot->GetBattleground();
    if (!bg)
        return nullptr;

    Unit* bestTarget = nullptr;
    float bestScore = -99999.0f;

    Battleground::BattlegroundPlayerMap const& players = bg->GetPlayers();
    for (auto const& [guid, player] : players)
    {
        if (!player || player == bot || !player->IsAlive() || !player->IsInWorld())
            continue;

        if (player->GetTeamId() == bot->GetTeamId())
            continue;

        if (!player->IsInMap(bot) || !player->InSamePhase(bot))
            continue;

        float dist = bot->GetDistance(player);
        if (dist > maxRange)
            continue;

        if (!bot->IsValidAttackTarget(player))
            continue;

        if (!bot->IsWithinLOSInMap(player))
            continue;

        float score = (maxRange - dist) * 2.0f;

        // Flag carriers are highest priority
        if (player->HasAura(BG_WS_SPELL_WARSONG_FLAG) ||
            player->HasAura(BG_WS_SPELL_SILVERWING_FLAG) ||
            player->HasAura(BG_EY_NETHERSTORM_FLAG_SPELL))
        {
            score += 250.0f;
        }

        // Low health execute
        if (player->GetHealthPct() < 35.0f)
            score += 70.0f;

        // Spell casting targets (interruptible)
        if (player->IsNonMeleeSpellCast(false))
            score += 35.0f;

        // Target currently attacking self
        if (player->GetVictim() == bot)
            score += 45.0f;

        // Healers die first in a real fight: the enemy's healing is what keeps the rest alive
        if (BotAI::GetRole(player->GetGUID()) == BotRole::Healer)
            score += 30.0f;

        if (score > bestScore)
        {
            bestScore = score;
            bestTarget = player;
        }
    }

    if (bestTarget)
        return bestTarget;

    // No player in reach: in the objective battlegrounds (Alterac Valley guards and bosses, Isle of Conquest and Strand of the Ancients
    // defenders) the opposition is creatures. Arenas and the flag/base maps have none worth the detour.
    BattlegroundTypeId const type = bg->GetCreditTypeID();
    if (!bg->isArena() && type != BATTLEGROUND_WS && type != BATTLEGROUND_AB && type != BATTLEGROUND_EY)
        if (Unit* creature = bot->SelectNearbyTarget(nullptr, std::min(maxRange, 30.0f)))
            if (!creature->IsPlayer() && creature->IsAlive() && bot->IsValidAttackTarget(creature))
                return creature;

    return nullptr;
}

static bool IsFlagCarrier(Player* bot)
{
    return bot->HasAura(BG_WS_SPELL_WARSONG_FLAG) || bot->HasAura(BG_WS_SPELL_SILVERWING_FLAG) ||
        bot->HasAura(BG_EY_NETHERSTORM_FLAG_SPELL);
}

// True when this bot should stop travelling and let the normal combat / healing logic run this tick. Before this, a bot walking to an
// objective never got to cast at anyone unless something had already put an enemy in its target slot, and a healer never healed
// while moving, so bots crossed whole fights doing nothing.
// acquisitionAllowed is false for a bot whose job is to walk a flag: it answers what attacks it, but does not start a fight on the way.
static bool ShouldFight(Player* bot, Battleground* bg, BotBGState& state, uint32 diff, float engageRadius, bool acquisitionAllowed)
{
    if (state.engageHoldMs > diff)
        state.engageHoldMs -= diff;
    else
        state.engageHoldMs = 0;

    // A flag carrier runs; only someone already on top of it is answered by the normal combat logic.
    bool const carrier = IsFlagCarrier(bot);

    BotRole const role = BotAI::GetRole(bot->GetGUID());
    if (role == BotRole::Healer && !carrier)
    {
        Battleground::BattlegroundPlayerMap const& players = bg->GetPlayers();
        for (auto const& [guid, ally] : players)
        {
            if (!ally || !ally->IsInWorld() || !ally->IsAlive() || ally->GetTeamId() != bot->GetTeamId())
                continue;
            if (ally->GetHealthPct() < 85.0f && bot->GetDistance(ally) < 35.0f && bot->IsWithinLOSInMap(ally))
            {
                state.engageHoldMs = 2500;
                return true;
            }
        }
    }

    // The attacker list keeps a bot in combat mode for 3 s after every hit, so an enemy shooting from 20 yards refreshed it forever. With
    // an objective in hand only attackers at arm's length count: the bot answers the fight it is in, not one it can walk out of.
    for (Unit* attacker : bot->getAttackers())
    {
        if (attacker && attacker->IsAlive() && bot->IsValidAttackTarget(attacker) && (!carrier || bot->GetDistance(attacker) < 8.0f) &&
            bot->GetDistance(attacker) <= engageRadius)
        {
            state.engageHoldMs = 3000;
            return true;
        }
    }

    if (carrier)
        return false;

    // Proactive acquisition. With an objective in hand the radius shrinks to arm's length: chasing every enemy within 30 yards is what
    // kept a whole team in the middle of the map. Attackers are handled above, so the bot still fights back instead of walking through a
    // fight it is already in, it just does not start a new one on the way to its base.
    if (acquisitionAllowed && BotBattlegroundAI::FindHostilePvPTarget(bot, engageRadius))
    {
        state.engageHoldMs = 3000;
        return true;
    }
    return state.engageHoldMs > 0;
}

bool BotBattlegroundAI::Update(Player* bot, uint32 diff)
{
    if (!bot || !bot->IsInWorld() || !bot->IsAlive())
        return false;

    BotBGState& state = s_bgStates[bot->GetGUID()];
    Battleground* bg = bot->GetBattleground();
    if (!bg)
    {
        BgPreGate(bot, state, diff, "not-in-bg", nullptr);
        return false;
    }

    BattlegroundStatus status = bg->GetStatus();

    if (status == STATUS_WAIT_JOIN)
    {
        PrepareBattleground(bot, state, bg, diff);
        return true;
    }

    if (status == STATUS_WAIT_LEAVE)
    {
        BgLog(bot, state, "match over");
        // Match ended: leave battleground after a short delay
        ReleaseAssignment(bot, state);
        state.leaveTimerMs += diff;
        if (state.leaveTimerMs > 6000)
        {
            bot->LeaveBattleground();
            state.leaveTimerMs = 0;
        }
        return true;
    }

    if (status != STATUS_IN_PROGRESS)
    {
        BgPreGate(bot, state, diff, "not-in-progress", bg);
        return false;
    }

    if (state.prepInstance == bg->GetInstanceID() && !state.prepGoal.barrier.IsEmpty())
    {
        GameObject* barrier = bot->GetMap() ? bot->GetMap()->GetGameObject(state.prepGoal.barrier) : nullptr;
        if (barrier && barrier->isSpawned() && barrier->GetGoState() == GO_STATE_READY)
        {
            BgPreGate(bot, state, diff, "gate-closed", bg);
            BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
            return true;
        }
    }

    if (BgLogEnabled())
    {
        state.snapshotMs += diff;
        if (state.snapshotMs >= 15000)
        {
            state.snapshotMs = 0;
            uint32 enemies = 0, allies = 0;
            for (auto const& [guid, other] : bg->GetPlayers())
                if (other && other->IsAlive() && other->IsInWorld())
                    (other->GetTeamId() == bot->GetTeamId() ? allies : enemies)++;
            Unit* victim = bot->GetVictim();
            LOG_INFO("module.coa-playerbots.bg", "BG snapshot {} team {} pos ({:.0f},{:.0f}) hp {:.0f}% moving {} mounted {} victim {} allies {} enemies {} score {}:{}",
                bot->GetName(), uint32(bot->GetTeamId()), bot->GetPositionX(), bot->GetPositionY(), bot->GetHealthPct(),
                bot->isMoving() ? 1 : 0, bot->IsMounted() ? 1 : 0, victim ? victim->GetName() : "-", allies, enemies,
                bg->GetTeamScore(TEAM_ALLIANCE), bg->GetTeamScore(TEAM_HORDE));
        }
    }


    // The objective is assigned before the gates below, not inside the handler they guard. The victim gate and objectiveCritical read
    // state.assignedNode, and that field used to be written only in HandleArathiBasin, which those gates kept from ever running: measured
    // twice on 253, 21 bots, zero handler entries, 0-0 for the whole match. The scoring itself lives once, in SelectNode().
    if (BgCaptureEnabled() && !state.defender && (state.assignedNode < 0 || state.assignedInstance != bg->GetInstanceID()))
        if (BattlegroundAB* ab = bg->ToBattlegroundAB())
            SelectNode(bot, state, ab);

    // A bot that stands on the base it is taking, or that already carries a flag, keeps driving the objective even while something is
    // shooting at it. That is the difference between a team that contests a base and a team that walks off it: one click starts the 60 s
    // capture timer, and from then on the bot's job is to hold the pole, not to win a duel next to it.
    bool objectiveCritical = false;
    // Whether this bot has an objective worth walking to right now, anywhere on the map. Unlike objectiveCritical this is not a proximity
    // test: it is the input that lets the objective win over proactive combat acquisition.
    bool objectivePending = false;
    if (BgCaptureEnabled())
    {
        // Warsong Flag / Silverwing Flag auras: the bot is the carrier, so it has to run home, not fight.
        if (bot->HasAura(23333) || bot->HasAura(23335))
        {
            objectiveCritical = true;
            objectivePending = true;
        }
        else if (bg->GetCreditTypeID() == BATTLEGROUND_AB)
        {
            BattlegroundAB* ab = static_cast<BattlegroundAB*>(bg);
            // A base worth taking is read from the battleground, not from state.assignedNode. That assignment is made inside
            // HandleArathiBasin, so keying this gate on it made the guard depend on the very handler it guards: no bot ever got an objective,
            // the handler was never entered, and a measured 21 bot match sat at 0-0 with zero handler entries for its whole 250 s.
            for (uint8 i = 0; i < BG_AB_DYNAMIC_NODES_COUNT; ++i)
                if (ab->GetCapturePointInfo(i)._ownerTeamId != bot->GetTeamId())
                {
                    objectivePending = true;
                    break;
                }

            // Only while the base is not ours yet: a companion holding an owned base still has to defend it,
            // and one that already took the base must be free to move on.
            if (state.assignedNode >= 0 && state.assignedNode < int8(BG_AB_DYNAMIC_NODES_COUNT))
            {
                uint8 const node = uint8(state.assignedNode);
                // Not ours and not yet contested by us: the only window in which one click still changes something. Once the 60 s timer
                // runs, there is nothing left to do at the pole, so the bot goes back to fighting instead of standing there as a target.
                CaptureABPointInfo const& point = ab->GetCapturePointInfo(node);
                bool const contestedByUs = point._state == uint8(BG_AB_NODE_STATE_ALLY_CONTESTED) + uint8(bot->GetTeamId());
                objectiveCritical = point._ownerTeamId != bot->GetTeamId() && !contestedByUs &&
                    bot->GetDistance2d(BG_AB_NodePositions[node][0], BG_AB_NodePositions[node][1]) <= 12.0f;
            }
        }
    }
    // A Warsong Gulch or Eye of the Storm match always leaves a flag to reach: enemy flag on its base, own flag carried or dropped, or the
    // room to hold. Those bots walk the flag instead of the middle of the map. Alterac Valley keeps the old acquisition radius: its
    // objective is killing the other general, and the fight on the road to him is the objective.
    if (!objectivePending && (bg->GetCreditTypeID() == BATTLEGROUND_WS || bg->GetCreditTypeID() == BATTLEGROUND_EY))
        objectivePending = true;

    if (!BgObjectivePriorityEnabled())
        objectivePending = false;

    // Engagement radius: with an objective in hand the bot only stops for a fight at arm's length. Both gates below use it, the victim it
    // already has and the attacker list that refreshes engageHoldMs every tick; a 20 yard enemy used to keep a bot 150 yards from its base.
    float const engageRadius = objectivePending ? 12.0f : 30.0f;

    // A flag battleground leaves every one of its bots with a flag to reach, so there an objective holder gives up proactive
    // acquisition entirely and only answers its attackers (see ShouldFight). Measured on 253: bots walked to within 21 yards of the
    // Warsong Gulch flag stand and stopped there, because the enemy they found at the door counted as a target. Arathi Basin keeps
    // acquisition: its objectiveRush radius above already outranks combat in the last 20 yards, and the basin runs that reached a
    // 630-630 score did so with acquisition on.
    bool const flagObjective = objectivePending && (bg->GetCreditTypeID() == BATTLEGROUND_WS || bg->GetCreditTypeID() == BATTLEGROUND_EY);

    // Final approach: within 20 yards of the base this bot was assigned the objective outranks the fight outright. The 12 yard arm's length rule alone
    // never lets anyone arrive: in a 21 bot brawl both teams stand on the same base, so every tick of every bot has an enemy inside
    // 12 yards (measured on 253: bots on the Blacksmith, zero clicks, 0-0). Past 20 yards the rule above is unchanged.
    bool const objectiveRush = objectivePending && state.assignedNode >= 0 && state.assignedNode < int8(BG_AB_DYNAMIC_NODES_COUNT) &&
        NodeDistance(bot, state) <= 20.0f;
    if (objectiveRush && state.rushLoggedNode != state.assignedNode)
    {
        // once per assigned node: proves the exemption fired because the bot was close to its base, not for some other reason
        state.rushLoggedNode = state.assignedNode;
        BgGoalLog(bot, state, diff, "AB", int(state.assignedNode), "objective-rush", true, NodeDistance(bot, state), true);
    }

    // If bot already in combat defending itself, let combat continue
    if (bot->GetVictim() && bot->GetVictim()->IsAlive() && bot->IsValidAttackTarget(bot->GetVictim()))
    {
        if (bot->IsMounted())
            BotMovement::RequestDismount(bot, MoveOwner::Battleground, DismountReason::Combat);
        if (!objectiveCritical && !objectiveRush && !(objectivePending && bot->GetDistance(bot->GetVictim()) > engageRadius))
        {
            if (objectivePending)
                BgGoalBlocked(bot, state, diff, bg, "victim");
            else
                BgPreGate(bot, state, diff, "victim", bg);
            return false;
        }
    }

    // A Warsong Gulch hunt is the one fight the objective gate has to allow. With both teams holding the other's flag every bot has a flag
    // objective, and turning acquisition off for all of them left seven bots stacked on the enemy carrier at 0 yd with victim 0 and
    // combat 0 (score 0:0). Only that carrier matters: inside 12 yards the bot may start the fight, which must not be widened to a general
    // "attack anything on the way" rule, because that is what keeps a team in the middle of the map instead of at its objective.
    bool const huntCarrierNear = [&]() {
        BattlegroundWS* ws = (bg->GetBgTypeID() == BATTLEGROUND_WS) ? static_cast<BattlegroundWS*>(bg) : nullptr;
        if (!ws || ws->GetFlagState(bot->GetTeamId()) != BG_WS_FLAG_STATE_ON_PLAYER)
            return false;
        Player* enemyCarrier = ObjectAccessor::FindPlayer(ws->GetFlagPickerGUID(bot->GetTeamId()));
        if (!enemyCarrier || !enemyCarrier->IsAlive() || bot->GetDistance(enemyCarrier) > 12.0f)
        {
            state.huntAcquireGranted = false;
            return false;
        }
        state.huntAcquireGranted = true;
        BgGoalLog(bot, state, diff, "WSG", 0, "hunt-acquire-allowed", true, bot->GetDistance(enemyCarrier));
        return true;
    }();
    if (ShouldFight(bot, bg, state, diff, engageRadius, !flagObjective || huntCarrierNear))
    {
        if (!objectiveCritical && !objectiveRush)
        {
            if (objectivePending)
                BgGoalBlocked(bot, state, diff, bg, "combat");
            else
                BgPreGate(bot, state, diff, "combat", bg);
            BgLog(bot, state, "fights");
            if (bot->IsMounted())
                BotMovement::RequestDismount(bot, MoveOwner::Battleground, DismountReason::Combat);
            BotMovement::ForceReleaseOwner(bot, MoveOwner::Battleground);
            return false;
        }
        BgLog(bot, state, "holds the objective while a fight goes on");
    }

    // Battleground Objectives have priority over proactive combat acquisition.
    // Flag carriers should not abandon the flag to fight a random enemy.
    // Objective handlers will defend against attackers while completing objectives.
    BattlegroundTypeId bgType = bg->GetCreditTypeID();

    // One line per bot per handler, once: a 2 bot match on 2026-12-17 logged snapshots and no gate line and no handler line at all, because
    // every branch inside the Warsong handler is silent when the flags are neither on base, dropped nor carried. Naming the handler the
    // gates let through turns that whole-chunk silence into a fact instead of a guess.
    if (state.lastLoggedDispatch != int16(bgType))
    {
        state.lastLoggedDispatch = int16(bgType);
        BgLog(bot, state, fmt::format("enters handler type={}", uint32(bgType)).c_str());
    }
    if (bg->isArena())
    {
        HandleArena(bot, bg, diff);
        return true;
    }
    switch (bgType)
    {
        case BATTLEGROUND_EY:
            if (BattlegroundEY* ey = bg->ToBattlegroundEY())
                HandleEyeOfTheStorm(bot, ey, diff);
            break;
        case BATTLEGROUND_WS:
            if (BattlegroundWS* ws = bg->ToBattlegroundWS())
                HandleWarsongGulch(bot, ws, diff);
            break;
        case BATTLEGROUND_AB:
            if (BattlegroundAB* ab = bg->ToBattlegroundAB())
                HandleArathiBasin(bot, ab, diff);
            break;
        case BATTLEGROUND_AV:
            HandleAlteracValley(bot, bg, diff);
            break;
        default:
            // No objective handler knows this battleground type: say so instead of letting the generic handler look like a working objective.
            BgPreGate(bot, state, diff, "unsupported-type", bg);
            HandleGenericBattleground(bot, bg, diff);
            break;
    }

    return true;
}

void BotBattlegroundAI::HandleEyeOfTheStorm(Player* bot, BattlegroundEY* bg, uint32 diff)
{
    BotBGState& state = s_bgStates[bot->GetGUID()];
    if (state.objectiveSwitchCooldownMs > diff)
        state.objectiveSwitchCooldownMs -= diff;
    else
        state.objectiveSwitchCooldownMs = 0;

    TeamId const myTeam = bot->GetTeamId();
    bool hasFlag = (bg->GetFlagPickerGUID() == bot->GetGUID()) || bot->HasAura(BG_EY_NETHERSTORM_FLAG_SPELL);
    if (hasFlag)
    {
        // Flag carrier: run to the nearest friendly-controlled tower to score!
        int bestTower = -1;
        float bestTowerDist = 99999.0f;

        for (uint8 p = 0; p < EY_POINTS_MAX; ++p)
        {
            if (bg->GetCapturePointInfo(p).IsUnderControl(myTeam))
            {
                float d = bot->GetDistance2d(BG_EY_TriggerPositions[p][0], BG_EY_TriggerPositions[p][1]);
                if (d < bestTowerDist)
                {
                    bestTowerDist = d;
                    bestTower = p;
                }
            }
        }

        if (bestTower >= 0)
        {
            if (bestTowerDist > 30.0f)
                TryMountForTravel(bot);
            if (bestTowerDist <= 8.0f)
            {
                // inside the tower's circle: report the trigger that scores the flag
                uint32 trigger = 0;
                switch (bestTower)
                {
                    case POINT_BLOOD_ELF:     trigger = AT_BLOOD_ELF_POINT; break;
                    case POINT_FEL_REAVER:    trigger = AT_FEL_REAVER_POINT; break;
                    case POINT_MAGE_TOWER:    trigger = AT_MAGE_TOWER_POINT; break;
                    case POINT_DRAENEI_RUINS: trigger = AT_DRAENEI_RUINS_POINT; break;
                    default: break;
                }
                if (trigger)
                    ReportAreaTrigger(bot, trigger);
                BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
                return;
            }
            Travel(bot, 0xE100 + bestTower, BG_EY_TriggerPositions[bestTower][0], BG_EY_TriggerPositions[bestTower][1],
                BG_EY_TriggerPositions[bestTower][2], 3.0f);
            return;
        }

        // No tower controlled yet: push the natural base so the team can capture it
        uint8 fallbackTower = (myTeam == TEAM_ALLIANCE) ? POINT_MAGE_TOWER : POINT_FEL_REAVER;
        Travel(bot, 0xE100 + fallbackTower, BG_EY_TriggerPositions[fallbackTower][0], BG_EY_TriggerPositions[fallbackTower][1],
            BG_EY_TriggerPositions[fallbackTower][2], 4.0f);
        return;
    }

    // Netherstorm Flag at center (x=2174.0f, y=1569.0f, z=1160.0f): a third of the team contests it, the rest take towers.
    if (bg->GetFlagPickerGUID().IsEmpty())
    {
        bool contestFlag = (bot->GetGUID().GetCounter() % 3 == 0) && BotAI::GetRole(bot->GetGUID()) != BotRole::Healer;
        float distToCenter = bot->GetDistance2d(2174.0f, 1569.0f);

        if (contestFlag || distToCenter < 40.0f)
        {
            if (distToCenter > 30.0f)
                TryMountForTravel(bot);

            if (distToCenter <= 10.0f)
            {
                GameObject* flagGO = bg->GetBGObject(BG_EY_OBJECT_FLAG_NETHERSTORM);
                if (flagGO && flagGO->isSpawned())
                {
                    TryInteractWithBGObject(bot, flagGO);
                    return;
                }
            }

            Travel(bot, 0xE1FF, 2174.0f, 1569.0f, 1160.0f, 4.0f);
            return;
        }
    }
    else if (bg->GetFlagPickerGUID() != bot->GetGUID())
    {
        // The flag is held. Our own carrier is escorted, the enemy's is hunted.
        if (Player* carrier = ObjectAccessor::FindPlayer(bg->GetFlagPickerGUID()))
        {
            bool const friendly = carrier->GetTeamId() == myTeam;
            if (!friendly || BotAI::GetRole(bot->GetGUID()) != BotRole::Dps || bot->GetGUID().GetCounter() % 2 == 0)
            {
                if (bot->GetDistance(carrier) > 30.0f)
                    TryMountForTravel(bot);
                Travel(bot, 0xE1FE, carrier->GetPositionX(), carrier->GetPositionY(), carrier->GetPositionZ(), friendly ? 6.0f : 3.0f);
                return;
            }
        }
    }

    // Tower assignment: each tower gets its share of the team, towers the team does not own come first
    if (state.objectiveSwitchCooldownMs == 0)
    {
        state.objectiveSwitchCooldownMs = 12000;
        int best = -1;
        float bestScore = 1.0e9f;
        for (uint8 p = 0; p < EY_POINTS_MAX; ++p)
        {
            float score = bot->GetDistance2d(BG_EY_TriggerPositions[p][0], BG_EY_TriggerPositions[p][1]);
            score += 160.0f * NodeLoad(bg, myTeam, p, state);
            if (bg->GetCapturePointInfo(p).IsUnderControl(myTeam))
                score += 350.0f; // held already
            else if (bg->GetCapturePointInfo(p).IsUnderControl())
                score -= 60.0f;  // enemy tower: worth the push
            if (score < bestScore)
            {
                bestScore = score;
                best = p;
            }
        }
        if (best >= 0)
        {
            state.targetObjectiveNode = uint32(best);
            AssignNode(bot, state, bg, uint8(best));
        }
    }

    uint8 targetPoint = state.targetObjectiveNode % EY_POINTS_MAX;
    float posX = BG_EY_TriggerPositions[targetPoint][0];
    float posY = BG_EY_TriggerPositions[targetPoint][1];
    float posZ = BG_EY_TriggerPositions[targetPoint][2];

    float distToPoint = bot->GetDistance2d(posX, posY);
    if (distToPoint > 30.0f)
        TryMountForTravel(bot);

    if (distToPoint > 12.0f)
    {
        NavStatus nav = Travel(bot, 0xE100 + targetPoint, posX, posY, posZ, 8.0f);
        if (nav == NavStatus::Stuck)
        {
            ReleaseAssignment(bot, state);
            state.objectiveSwitchCooldownMs = 0;
        }
    }
    else
    {
        BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
    }
}

void BotBattlegroundAI::HandleWarsongGulch(Player* bot, BattlegroundWS* bg, uint32 diff)
{
    BotBGState& state = s_bgStates[bot->GetGUID()];
    TeamId myTeam = bot->GetTeamId();
    TeamId enemyTeam = (myTeam == TEAM_ALLIANCE) ? TEAM_HORDE : TEAM_ALLIANCE;

    constexpr float A_FLAG_X = 1515.0f, A_FLAG_Y = 1473.0f, A_FLAG_Z = 352.0f;
    constexpr float H_FLAG_X = 933.0f,  H_FLAG_Y = 1433.0f, H_FLAG_Z = 345.0f;

    float homeX = (myTeam == TEAM_ALLIANCE) ? A_FLAG_X : H_FLAG_X;
    float homeY = (myTeam == TEAM_ALLIANCE) ? A_FLAG_Y : H_FLAG_Y;
    float homeZ = (myTeam == TEAM_ALLIANCE) ? A_FLAG_Z : H_FLAG_Z;

    float enemyX = (myTeam == TEAM_ALLIANCE) ? H_FLAG_X : A_FLAG_X;
    float enemyY = (myTeam == TEAM_ALLIANCE) ? H_FLAG_Y : A_FLAG_Y;
    float enemyZ = (myTeam == TEAM_ALLIANCE) ? H_FLAG_Z : A_FLAG_Z;

    // The constants above are only rough (the Horde one is 17 yards and the Alliance one 25 yards from the real flag stand), so bots stood in
    // the enemy flag room beyond interaction range and never took the flag. The flag objects know where they are.
    uint32 const homeFlagObject = (myTeam == TEAM_ALLIANCE) ? BG_WS_OBJECT_A_FLAG : BG_WS_OBJECT_H_FLAG;
    uint32 const enemyFlagObject = (myTeam == TEAM_ALLIANCE) ? BG_WS_OBJECT_H_FLAG : BG_WS_OBJECT_A_FLAG;
    if (GameObject* homeFlag = bg->GetBGObject(homeFlagObject))
    {
        homeX = homeFlag->GetPositionX();
        homeY = homeFlag->GetPositionY();
        homeZ = homeFlag->GetPositionZ();
    }
    GameObject* enemyFlag = bg->GetBGObject(enemyFlagObject);
    if (enemyFlag)
    {
        enemyX = enemyFlag->GetPositionX();
        enemyY = enemyFlag->GetPositionY();
        enemyZ = enemyFlag->GetPositionZ();
    }

    bool isCarrier = (bg->GetFlagPickerGUID(TEAM_ALLIANCE) == bot->GetGUID()) ||
                     (bg->GetFlagPickerGUID(TEAM_HORDE) == bot->GetGUID()) ||
                     IsFlagCarrier(bot);

    // 1. Bot is flag carrier: run to friendly flag room
    if (isCarrier)
    {
        BgLog(bot, state, "carries the flag home");
        // Own flag is out in the enemy's hands: standing on our stand cannot score (WSG requires our flag at base), and the whole
        // 400 s sample showed both carriers camping their stands at 0-0. Join the hunt for whoever holds our flag instead, and come
        // back to score once it is home.
        if (bg->GetFlagState(myTeam) == BG_WS_FLAG_STATE_ON_PLAYER)
        {
            float const distHomeWait = bot->GetDistance2d(homeX, homeY);
            if (Player* thief = ObjectAccessor::FindPlayer(bg->GetFlagPickerGUID(myTeam)))
            {
                // Waiting on the stand itself blocks the door for everyone else, so the carrier only announces the wait and then
                // walks out to meet whoever holds our flag.
                BgGoalLog(bot, state, diff, "WSG", 0, distHomeWait <= 6.0f ? "carrier-waits-own-flag" : "carrier-hunts-own-flag",
                          false, bot->GetDistance(thief));
                if (bot->GetDistance(thief) > 30.0f)
                    TryMountForTravel(bot);
                Travel(bot, 0xA103, thief->GetPositionX(), thief->GetPositionY(), thief->GetPositionZ(), 3.0f);
                return;
            }
            // Nobody to hunt (the holder left the instance): step off the stand and hold the room entrance instead of idling on it.
            BgGoalLog(bot, state, diff, "WSG", 0, "carrier-hold-off-stand", false, distHomeWait);
            float const dx = enemyX - homeX, dy = enemyY - homeY;
            float const len = std::max(1.0f, std::sqrt(dx * dx + dy * dy));
            Travel(bot, 0xA104, homeX + dx / len * 8.0f, homeY + dy / len * 8.0f, homeZ, 3.0f);
            return;
        }
        float distHome = bot->GetDistance2d(homeX, homeY);
        // A carrier that stalled within sight of its own stand (observed at 5.7 yd with moving 0) never entered the area trigger, so the
        // last stretch is walked straight at the stand instead of through the flag-room lane's checkpoints.
        if (distHome > 2.0f && distHome <= 12.0f)
        {
            // The capture is counted only when the carrier actually enters the flag's area trigger, and 4.4-5.0 yd measured on 253 was
            // outside it: the carrier keeps walking to the stand's centre instead of reporting the trigger from arm's length.
            BgGoalLog(bot, state, diff, "WSG", 0, state.carrierFinalLegLogged ? "carrier-at-stand-too-far-repeat" : "carrier-at-stand-too-far",
                      false, distHome);
            state.carrierFinalLegLogged = true;
            NavStatus nav = BotMovement::Navigate(bot, MoveOwner::Battleground, 0xA1FF, homeX, homeY, homeZ, 1.0f, nullptr, true, true);
            if (nav == NavStatus::Blocked || nav == NavStatus::Stuck)
            {
                BgGoalLog(bot, state, diff, "WSG", 0, "carrier-final-leg-blocked", false, distHome);
                state.carrierFinalLegLogged = false;
                ReleaseAssignment(bot, state);
                state.objectiveSwitchCooldownMs = 0;
            }
            return;
        }
        if (distHome > 12.0f)
        {
            BgGoalLog(bot, state, diff, "WSG", 0, "wants-carry-flag-home", false, distHome);
            TravelIntoFlagRoom(bot, state, bg, 0xA100, homeX, homeY, homeZ, 3.0f);
        }
        else
        {
            // at the flag stand: the capture counts when the carrier enters the trigger and the own flag is home
            BgGoalLog(bot, state, diff, "WSG", 0, "carrier-report-trigger", true, distHome);
            state.carrierFinalLegLogged = false;
            if (bg->GetFlagState(myTeam) == BG_WS_FLAG_STATE_ON_BASE)
                ReportAreaTrigger(bot, myTeam == TEAM_HORDE ? uint32(BG_WS_TRIGGER_HORDE_FLAG_SPAWN) : uint32(BG_WS_TRIGGER_ALLIANCE_FLAG_SPAWN));
            BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
        }
        return;
    }
    state.carrierFinalLegLogged = false;

    // 2. Friendly flag dropped on ground nearby: return it!
    if (bg->GetFlagState(myTeam) == BG_WS_FLAG_STATE_ON_GROUND)
    {
        uint32 flagObjType = (myTeam == TEAM_ALLIANCE) ? BG_WS_OBJECT_A_FLAG : BG_WS_OBJECT_H_FLAG;
        if (GameObject* droppedFlag = bg->GetBGObject(flagObjType))
        {
            float dist = bot->GetDistance(droppedFlag);
            if (dist < 80.0f)
            {
                if (dist > 25.0f)
                    TryMountForTravel(bot);

                if (dist <= 9.0f && BgCaptureEnabled() && TryInteractWithBGObject(bot, droppedFlag, &state.pickupTraceAt, "wsg-return-own"))
                {
                    BgSuccessLog(bot, "WSG", 0, "returned-own-flag", dist);
                    return;
                }
                BgGoalLog(bot, state, diff, "WSG", 0, "own-flag-approach", false, dist);

                Travel(bot, 0xA101, droppedFlag->GetPositionX(), droppedFlag->GetPositionY(), droppedFlag->GetPositionZ(), 3.0f);
                return;
            }
        }
    }

    // 3. Enemy carrier active: hunt them down
    if (bg->GetFlagState(myTeam) == BG_WS_FLAG_STATE_ON_PLAYER)
    {
        ObjectGuid enemyCarrierGuid = bg->GetFlagPickerGUID(myTeam);
        if (Player* carrier = ObjectAccessor::FindPlayer(enemyCarrierGuid))
        {
            float distToCarrier = bot->GetDistance(carrier);
            // One line per 30 s is enough to prove the hunt branch runs; without it a match where nobody reaches the carrier looks
            // identical to a match where the branch was never entered.
            BgGoalLog(bot, state, diff, "WSG", 0, "hunts-the-enemy-carrier", false, distToCarrier);
            // Same-coordinate-but-no-attack needs one line that tells a relation refusal from an acquisition refusal: the objective
            // gate passes acquisitionAllowed=false while a flag objective is in hand, so "victim 0 combat 0 acq 0" means the bot was
            // never allowed to start the fight, not that it could not see a hostile.
            uint32 const nowHunt = getMSTime();
            if (state.huntCheckMs == 0 || nowHunt - state.huntCheckMs >= 30000)
            {
                state.huntCheckMs = nowHunt;
                LOG_INFO("module.bots.battleground", "BG hunt-check bot {} team {} inst={} carrier {} team {} dist {:.1f} rel {} alive {} atk {} victim {} combat {} acq {} moving {}",
                         bot->GetName(), static_cast<uint32>(bot->GetTeamId()), bg->GetInstanceID(), carrier->GetName(),
                         static_cast<uint32>(carrier->GetTeamId()), distToCarrier, bot->IsHostileTo(carrier) ? 1 : 0,
                         carrier->IsAlive() ? 1 : 0, bot->IsValidAttackTarget(carrier) ? 1 : 0, bot->GetVictim() ? 1 : 0,
                         bot->IsInCombat() ? 1 : 0, state.huntAcquireGranted ? 1 : 0, bot->isMoving() ? 1 : 0);
            }
            if (distToCarrier > 30.0f)
                TryMountForTravel(bot);

            Travel(bot, 0xA102, carrier->GetPositionX(), carrier->GetPositionY(), carrier->GetPositionZ(), 3.0f);
            return;
        }
    }

    // Defenders: a fifth of the team, healers and tanks first, holds the home flag room while the others attack. The room is where
    // the enemy carrier has to be stopped and where a returned flag has to be waiting for a capture to count.
    BotRole const role = BotAI::GetRole(bot->GetGUID());
    uint32 const seed = uint32(bot->GetGUID().GetCounter() % 10);
    bool const defender = (role == BotRole::Tank && seed < 6) || (role == BotRole::Healer && seed < 4) || (role == BotRole::Dps && seed < 2);
    if (defender)
    {
        BgLog(bot, state, "defends the flag room");
        float distHome = bot->GetDistance2d(homeX, homeY);
        if (distHome > 30.0f)
        {
            TryMountForTravel(bot);
            BgGoalLog(bot, state, diff, "WSG", 1, "wants-travel-home-room", false, distHome);
        TravelIntoFlagRoom(bot, state, bg, 0xA103, homeX, homeY, homeZ, 12.0f);
        }
        else
        {
            BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
        }
        return;
    }

    // 4. Enemy flag at base: assault enemy flag room and grab it
    // 4. Enemy flag at base: assault the enemy flag room and grab it. Taking the ON_BASE flag has no distance guard on the server side
    // (BattlegroundWS::EventPlayerClickedOnFlag only distances the ON_GROUND entries), so the planar gate below is our own courtesy limit;
    // the 4 yard vertical cabin beside it keeps a bot that stands on the floor underneath from taking a flag that rests on the balcony above.
    // Travel always goes to the flag's own coordinates: the room constants are 17-25 yards off the real stands.
    if (bg->GetFlagState(enemyTeam) == BG_WS_FLAG_STATE_ON_BASE)
    {
        float const distXy = bot->GetDistance2d(enemyX, enemyY);
        float distZ = bot->GetPositionZ() - enemyZ;
        if (distZ < 0.0f)
            distZ = -distZ;
        float const dist3d = enemyFlag ? bot->GetDistance(enemyFlag) : 0.0f;

        BgLog(bot, state, "attacks the enemy flag room");
        if (distXy > 30.0f)
            TryMountForTravel(bot);

        // One trace line per bot per 30 seconds: separates "short sideways" from "short upwards" without touching the movement path.
        state.flagTraceMs += diff;
        if (state.flagTraceMs >= 30000)
        {
            state.flagTraceMs = 0;
            char trace[72];
            std::snprintf(trace, sizeof(trace), "dist-to-flag xy %.1f dz %.1f dist3d %.1f", distXy, distZ, dist3d);
            BgGoalLog(bot, state, diff, "WSG", 1, trace, false, distXy);
        }

        if (enemyFlag && enemyFlag->isSpawned() && distXy <= 9.0f && distZ <= 4.0f && BgCaptureEnabled())
        {
            bool const used = TryInteractWithBGObject(bot, enemyFlag, &state.pickupTraceAt, "wsg-pickup-enemy");
            bool const taken = bg->GetFlagState(enemyTeam) != BG_WS_FLAG_STATE_ON_BASE;
            if (taken)
            {
                BgSuccessLog(bot, "WSG", 1, "picked-up-enemy-flag", dist3d);
                return;
            }
            // Gates passed and the click was dispatched, yet the flag is still on its base. The handler returns void in this fork
            // (Battleground.h:528), so it is asked directly at most once per two seconds and the flag state before and after is the record.
            uint32 const nowMs = getMSTime();
            bool const mayAskHandler = !state.handlerCallAt || getMSTimeDiff(state.handlerCallAt, nowMs) >= 2000;
            if (used && mayAskHandler)
            {
                state.handlerCallAt = nowMs;
                bg->EventPlayerClickedOnFlag(bot, enemyFlag);
                bool const takenAfter = bg->GetFlagState(enemyTeam) != BG_WS_FLAG_STATE_ON_BASE;
                // Straight to the log, not through BgGoalLog: its one-line-per-bot-30 s throttle swallowed the answer twelve times in the
                // first measured match. No extra throttle here either: the attempt line above already stamped pickupTraceAt, so reusing that
                // field swallowed this line too, and handlerCallAt already limits the call itself to once per two seconds.
                if (BgLogEnabled())
                {
                    LOG_INFO("module.coa-playerbots.bg",
                        "BG object handler-call bot {} purpose wsg-pickup-enemy entry {} taken {} dist3d {:.1f} dist2d {:.1f} dz {:.1f}",
                        bot->GetName(), uint32(enemyFlag->GetEntry()), takenAfter ? 1 : 0, dist3d, distXy, distZ);
                }
                if (takenAfter)
                    return;
            }
        }
        BgGoalLog(bot, state, diff, "WSG", 1, "enemy-flag-approach", false, distXy);

        if (distXy <= 15.0f && distZ > 4.0f)
        {
            // Planar arrival on the wrong floor: pull the arrival radius in so the navmesh finishes the ramp instead of stopping below the stand.
            TravelIntoFlagRoom(bot, state, bg, 0xA104, enemyX, enemyY, enemyZ, 0.5f);
            return;
        }

        BgGoalLog(bot, state, diff, "WSG", 1, "wants-travel-enemy-flag", false, distXy);
        TravelIntoFlagRoom(bot, state, bg, 0xA104, enemyX, enemyY, enemyZ, 1.5f);
        return;
    }

    // 5. Friendly carrier active: escort friendly carrier
    if (bg->GetFlagState(enemyTeam) == BG_WS_FLAG_STATE_ON_PLAYER)
    {
        ObjectGuid friendlyCarrierGuid = bg->GetFlagPickerGUID(enemyTeam);
        if (Player* carrier = ObjectAccessor::FindPlayer(friendlyCarrierGuid))
        {
            float distToCarrier = bot->GetDistance(carrier);
            if (distToCarrier > 30.0f)
                TryMountForTravel(bot);

            if (distToCarrier > 8.0f)
                Travel(bot, 0xA105, carrier->GetPositionX(), carrier->GetPositionY(), carrier->GetPositionZ(), 6.0f);
            else
                BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
            return;
        }
    }

    // Default: patrol mid field
    float distMid = bot->GetDistance2d(1224.0f, 1453.0f);
    if (distMid > 25.0f)
    {
        TryMountForTravel(bot);
        Travel(bot, 0xA106, 1224.0f, 1453.0f, 335.0f, 10.0f);
    }
}

void BotBattlegroundAI::HandleArathiBasin(Player* bot, BattlegroundAB* bg, uint32 diff)
{
    BotBGState& state = s_bgStates[bot->GetGUID()];
    if (state.objectiveSwitchCooldownMs > diff)
        state.objectiveSwitchCooldownMs -= diff;
    else
        state.objectiveSwitchCooldownMs = 0;
    if (state.buffCooldownMs > diff)
        state.buffCooldownMs -= diff;
    else
        state.buffCooldownMs = 0;

    TeamId myTeam = bot->GetTeamId();

    // A defender stays on the base it holds while the base is ours; the fight comes to it (ShouldFight takes over when it does)
    if (state.defender && state.assignedNode >= 0)
    {
        uint8 heldNode = uint8(state.assignedNode);
        if (bg->GetCapturePointInfo(heldNode)._ownerTeamId == myTeam)
        {
            BgLog(bot, state, "defends a base");
            float distToNode = bot->GetDistance2d(BG_AB_NodePositions[heldNode][0], BG_AB_NodePositions[heldNode][1]);
            if (distToNode > 14.0f)
                Travel(bot, 0xAB00 + heldNode, BG_AB_NodePositions[heldNode][0], BG_AB_NodePositions[heldNode][1],
                    BG_AB_NodePositions[heldNode][2], 8.0f);
            else
                BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
            return;
        }
        // lost it: back to the normal selection below
        ReleaseAssignment(bot, state);
        state.objectiveSwitchCooldownMs = 0;
    }

    // Hysteresis: a bot keeps its base until the base is ours. Re-scoring every 15 seconds sent the whole team from base to base
    // (800 base changes in nine minutes) and almost nothing was captured.
    if (state.objectiveSwitchCooldownMs == 0 && state.assignedNode >= 0 && state.assignedInstance == bg->GetInstanceID() &&
        bg->GetCapturePointInfo(uint8(state.assignedNode))._ownerTeamId != myTeam)
    {
        state.targetObjectiveNode = uint32(state.assignedNode);
        state.objectiveSwitchCooldownMs = 15000;
    }

    if (state.objectiveSwitchCooldownMs == 0)
    {
        state.objectiveSwitchCooldownMs = 15000;
        // same scoring as the pre-gate assignment in Update(), single implementation
        if (SelectNode(bot, state, bg))
        {
            static char const* const nodeNames[] = { "picks the Stables", "picks the Blacksmith", "picks the Farm", "picks the Lumber Mill", "picks the Gold Mine" };
            BgLog(bot, state, nodeNames[state.targetObjectiveNode % 5]);
        }
    }

    uint8 node = state.targetObjectiveNode % BG_AB_DYNAMIC_NODES_COUNT;
    float posX = BG_AB_NodePositions[node][0];
    float posY = BG_AB_NodePositions[node][1];
    float posZ = BG_AB_NodePositions[node][2];

    float dist = bot->GetDistance2d(posX, posY);

    // Power-ups: the buff spawns sit along the roads; a short detour picks one up (they trigger on touch)
    if (state.buffCooldownMs == 0 && dist > 40.0f)
    {
        for (uint8 b = 0; b < BG_AB_DYNAMIC_NODES_COUNT; ++b)
        {
            if (bot->GetDistance2d(BG_AB_BuffPositions[b][0], BG_AB_BuffPositions[b][1]) < 28.0f)
            {
                state.buffCooldownMs = 20000;
                Travel(bot, 0xAB80 + b, BG_AB_BuffPositions[b][0], BG_AB_BuffPositions[b][1], BG_AB_BuffPositions[b][2], 2.0f);
                return;
            }
        }
    }

    BgLog(bot, state, "goes to a base");
    // Answers "is the objective branch running at all, and how far is the bot from its base": before this line a match in which the branch
    // was never entered looked exactly like a match in which the bots could not reach a base.
    BgGoalLog(bot, state, diff, "AB", int(node), "wants-travel-node", false, dist);
    if (dist > 30.0f)
        TryMountForTravel(bot);

    // Once the bot is near its base the banner decides where it goes (the banner can stand 15-20 yards from the node point, and
    // switching between "walk to the node" and "walk to the banner" every tick left the whole team thrashing on the spot).
    if (dist <= 40.0f)
    {
        CaptureABPointInfo const& point = bg->GetCapturePointInfo(node);
        // Our team already contests this base: the click landed and the 60 s capture timer runs on its own. Re-clicking is refused by
        // the battleground and keeps the bot pinned to the pole, so it holds the point instead.
        bool const contestedByUs = point._state == uint8(BG_AB_NODE_STATE_ALLY_CONTESTED) + uint8(myTeam);
        if (point._ownerTeamId != myTeam && !contestedByUs)
        {
            GameObject* nearest = nullptr;
            float nearestDist = 9999.0f;
            for (uint32 obj = BG_AB_OBJECT_BANNER_NEUTRAL; obj < static_cast<uint8>(BG_AB_DYNAMIC_NODES_COUNT) * BG_AB_OBJECTS_PER_NODE; ++obj)
            {
                GameObject* banner = bg->GetBGObject(obj);
                if (!banner || !banner->isSpawned() || banner->GetGoState() != GO_STATE_READY || !bot->CanUseBattlegroundObject(banner))
                    continue;
                float const d = bot->GetDistance(banner);
                if (d < nearestDist && banner->GetDistance2d(posX, posY) < 30.0f)
                {
                    nearestDist = d;
                    nearest = banner;
                }
            }
            if (nearest)
            {
                BgLog(bot, state, "captures a base");
                if (nearestDist < 0.5f)
                {
                    // standing inside the pole: step off before clicking, the click wants a little distance
                    Travel(bot, 0xABB1 + node, nearest->GetPositionX() + 1.5f, nearest->GetPositionY() + 1.5f, nearest->GetPositionZ(), 0.8f);
                    return;
                }
                if (nearestDist <= 9.0f && BgCaptureEnabled())
                {
                    char const* step = "-";
                    bool clicked = ClickBattlegroundObject(bot, bg, nearest, step);
                    // A "true" only means the click was sent: the handler refuses an owned or already contested base, and a node that
                    // is still neutral afterwards was refused as well (gate not open yet, node out of reach). Log it the way it went.
                    if (clicked && bg->GetCapturePointInfo(node)._state == uint8(BG_AB_NODE_STATE_NEUTRAL))
                        clicked = false;
                    BgGoalLog(bot, state, diff, "AB", int(node), step, clicked, nearestDist);
                    if (clicked)
                        return;
                }
                BgGoalLog(bot, state, diff, "AB", int(node), "approach", false, nearestDist);
                Travel(bot, 0xABB0 + node, nearest->GetPositionX(), nearest->GetPositionY(), nearest->GetPositionZ(), 1.5f);
                return;
            }
        }
        else if (dist <= 14.0f && !NodeHasDefender(bg, myTeam, node, bot) && state.assignedNode == int8(node))
        {
            // captured and nobody is holding it: this bot stays
            s_nodeDefender[NodeKey(bg->GetInstanceID(), uint8(myTeam), node)] = bot->GetGUID();
            state.defender = true;
            BgLog(bot, state, "becomes a base defender");
        }
        if (dist <= 14.0f)
        {
            BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
            return;
        }
    }

    NavStatus nav = Travel(bot, 0xAB00 + node, posX, posY, posZ, 4.0f);
    if (nav == NavStatus::Stuck)
    {
        ReleaseAssignment(bot, state);
        state.objectiveSwitchCooldownMs = 0;
    }
}

void BotBattlegroundAI::HandleAlteracValley(Player* bot, Battleground* /*bg*/, uint32 diff)
{
    BotBGState& state = s_bgStates[bot->GetGUID()];
    if (state.objectiveSwitchCooldownMs > diff)
        state.objectiveSwitchCooldownMs -= diff;
    else
        state.objectiveSwitchCooldownMs = 0;

    // Alterac Valley is won by killing the other side's general. The two armies meet in the middle of the valley and fight through
    // the guards and bunkers on the way (ShouldFight sends a bot into every guard and player it passes), a few bots stay home.
    constexpr float VANNDAR_X = 722.4f, VANNDAR_Y = -10.9f, VANNDAR_Z = 50.2f;        // Alliance general (Dun Baldar)
    constexpr float DREKTHAR_X = -1371.0f, DREKTHAR_Y = -219.8f, DREKTHAR_Z = 98.4f;  // Horde general (Frostwolf Keep)

    TeamId const myTeam = bot->GetTeamId();
    float const homeX = myTeam == TEAM_ALLIANCE ? VANNDAR_X : DREKTHAR_X;
    float const homeY = myTeam == TEAM_ALLIANCE ? VANNDAR_Y : DREKTHAR_Y;
    float const homeZ = myTeam == TEAM_ALLIANCE ? VANNDAR_Z : DREKTHAR_Z;
    float const goalX = myTeam == TEAM_ALLIANCE ? DREKTHAR_X : VANNDAR_X;
    float const goalY = myTeam == TEAM_ALLIANCE ? DREKTHAR_Y : VANNDAR_Y;
    float const goalZ = myTeam == TEAM_ALLIANCE ? DREKTHAR_Z : VANNDAR_Z;

    BotRole const role = BotAI::GetRole(bot->GetGUID());
    uint32 const seed = uint32(bot->GetGUID().GetCounter() % 10);
    bool const defender = (role == BotRole::Healer && seed < 2) || (role == BotRole::Tank && seed < 3);
    if (defender)
    {
        if (bot->GetDistance2d(homeX, homeY) > 40.0f)
        {
            TryMountForTravel(bot);
            Travel(bot, 0xA700, homeX, homeY, homeZ, 20.0f);
        }
        else
        {
            BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
        }
        return;
    }

    // March along the valley road, one waypoint at a time
    BgWaypoint const* route = myTeam == TEAM_ALLIANCE ? BgRoutes::AvAllianceMarch : BgRoutes::AvHordeMarch;
    int32 const routeSize = myTeam == TEAM_ALLIANCE ? int32(std::size(BgRoutes::AvAllianceMarch)) : int32(std::size(BgRoutes::AvHordeMarch));
    auto nearestWaypoint = [&]() -> int32
    {
        int32 best = 0;
        float bestDist = 1.0e9f;
        for (int32 i = 0; i < routeSize; ++i)
        {
            float const d = bot->GetDistance2d(route[i].x, route[i].y);
            if (d < bestDist)
            {
                bestDist = d;
                best = i;
            }
        }
        return best;
    };
    if (state.routeIndex < 0 || state.routeIndex >= routeSize || bot->GetDistance2d(route[state.routeIndex].x, route[state.routeIndex].y) > 200.0f)
        state.routeIndex = nearestWaypoint(); // first tick, or the bot died and came back at a graveyard

    BgLog(bot, state, "marches on the enemy general");
    if (state.routeIndex < routeSize - 1 && bot->GetDistance2d(route[state.routeIndex].x, route[state.routeIndex].y) < 12.0f)
        ++state.routeIndex;

    if (state.routeIndex < routeSize - 1 || bot->GetDistance2d(goalX, goalY) > 40.0f)
    {
        BgWaypoint const& wp = route[state.routeIndex];
        if (state.routeIndex == routeSize - 1)
            Travel(bot, 0xA701, goalX, goalY, goalZ, 10.0f);
        else
        {
            if (bot->GetDistance2d(wp.x, wp.y) > 60.0f)
                TryMountForTravel(bot);
            Travel(bot, 0xA710 + uint64(state.routeIndex), wp.x, wp.y, wp.z, 6.0f);
        }
    }
    else
    {
        BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
    }
}

void BotBattlegroundAI::HandleArena(Player* bot, Battleground* bg, uint32 /*diff*/)
{
    // Melee and tanks walk at the nearest enemy until it is in reach and ShouldFight takes over. Healers and ranged damage dealers
    // ("squishy") do not: a healer stays with the team and a caster holds a cast range from the nearest enemy, stepping back when a
    // fighter closes in. (Zyth45's CoA arena tactics place bots by role for the same reason: every CoA bot is one class id, so a
    // class-based placement sent all of them to the melee spot.)
    BotRole const role = BotAI::GetRole(bot->GetGUID());
    BotAI::SpecStatModel const* model = BotAI::FindSpecStatModel(bot->getClass(), bot->GetPlayerSetting("core.ascension_active_spec", 0).value);
    bool const squishy = role == BotRole::Healer || bot->getClass() == 21 /* Ranger */ ||
        (model && (model->primary == 5 || model->primary == 6) && role != BotRole::Tank);
    if (!squishy)
    {
        HandleGenericBattleground(bot, bg, 0);
        return;
    }

    Player* nearestEnemy = nullptr;
    float nearestEnemyDist = 99999.0f;
    Player* nearestAlly = nullptr;
    float nearestAllyDist = 99999.0f;
    for (auto const& [guid, other] : bg->GetPlayers())
    {
        if (!other || other == bot || !other->IsAlive() || !other->IsInWorld() || !other->IsInMap(bot))
            continue;
        float const d = bot->GetDistance(other);
        if (other->GetTeamId() == bot->GetTeamId())
        {
            if (d < nearestAllyDist)
            {
                nearestAllyDist = d;
                nearestAlly = other;
            }
        }
        else if (d < nearestEnemyDist)
        {
            nearestEnemyDist = d;
            nearestEnemy = other;
        }
    }

    if (nearestEnemy && nearestEnemyDist < 12.0f)
    {
        // somebody is on top of us: back off along the line away from it, toward the team if there is one
        float dx = bot->GetPositionX() - nearestEnemy->GetPositionX();
        float dy = bot->GetPositionY() - nearestEnemy->GetPositionY();
        float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.1f)
            len = 1.0f;
        float tx = bot->GetPositionX() + dx / len * 10.0f;
        float ty = bot->GetPositionY() + dy / len * 10.0f;
        if (nearestAlly)
        {
            tx = (tx + nearestAlly->GetPositionX()) / 2.0f;
            ty = (ty + nearestAlly->GetPositionY()) / 2.0f;
        }
        Travel(bot, 0xAE01, tx, ty, bot->GetPositionZ(), 3.0f);
        return;
    }

    if (role == BotRole::Healer && nearestAlly && (!nearestEnemy || nearestEnemyDist > 24.0f))
    {
        if (nearestAllyDist > 18.0f)
            Travel(bot, 0xAE00, nearestAlly->GetPositionX(), nearestAlly->GetPositionY(), nearestAlly->GetPositionZ(), 10.0f);
        else
            BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
        return;
    }

    if (nearestEnemy && nearestEnemyDist > 34.0f)
    {
        // close to casting range (about 28 yards) and no further
        float dx = bot->GetPositionX() - nearestEnemy->GetPositionX();
        float dy = bot->GetPositionY() - nearestEnemy->GetPositionY();
        float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.1f)
            len = 1.0f;
        float tx = nearestEnemy->GetPositionX() + dx / len * 28.0f;
        float ty = nearestEnemy->GetPositionY() + dy / len * 28.0f;
        Travel(bot, 0xAE02, tx, ty, nearestEnemy->GetPositionZ(), 4.0f);
        return;
    }

    BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
}

void BotBattlegroundAI::HandleGenericBattleground(Player* bot, Battleground* bg, uint32 /*diff*/)
{
    // Search for closest enemy player anywhere on the map
    Player* closestEnemy = nullptr;
    float closestDist = 99999.0f;

    Battleground::BattlegroundPlayerMap const& players = bg->GetPlayers();
    for (auto const& [guid, player] : players)
    {
        if (!player || player == bot || !player->IsAlive() || !player->IsInWorld())
            continue;

        if (player->GetTeamId() == bot->GetTeamId())
            continue;

        if (!player->IsInMap(bot) || !player->InSamePhase(bot))
            continue;

        float dist = bot->GetDistance(player);
        if (dist < closestDist)
        {
            closestDist = dist;
            closestEnemy = player;
        }
    }

    if (closestEnemy)
    {
        if (closestDist > 30.0f)
            TryMountForTravel(bot);

        Travel(bot, 0xAF00, closestEnemy->GetPositionX(), closestEnemy->GetPositionY(), closestEnemy->GetPositionZ(), 8.0f);
    }
}
