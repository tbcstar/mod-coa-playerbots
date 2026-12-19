/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "dungeon/DcRezParty.h"
#include "dungeon/DcNeverTargetRegistry.h"
#include "dungeon/DcRezDecision.h"
#include "BotAI.h"
#include "BotMovement.h"
#include "BotMgr.h"
#include "CellImpl.h"
#include "Creature.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"
#include <algorithm>
#include <list>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
    constexpr float REZ_COMFORT_RANGE = 20.0f;
    constexpr float REZ_CORPSE_HOSTILE_RADIUS = 20.0f;
    constexpr float REZ_WALK_ACCEPT_RADIUS = 1.5f;
    constexpr uint32 REZ_RECOVERY_TIMEOUT_MS = 90000;
    constexpr uint32 REZ_SPELL_SCAN_TTL_MS = 60000;

    bool IsResurrectSpell(SpellInfo const* info)
    {
        if (!info)
            return false;
        return info->HasEffect(SPELL_EFFECT_RESURRECT) || info->HasEffect(SPELL_EFFECT_RESURRECT_NEW);
    }

    struct ResurrectScan
    {
        std::vector<uint32> spellIds;
        uint32 scannedMs = 0;
    };

    std::mutex g_scanMutex;
    std::unordered_map<uint64, ResurrectScan> g_scanCache;

    SpellInfo const* KnownResurrectSpell(Player* player)
    {
        if (!player)
            return nullptr;

        uint64 const key = player->GetGUID().GetRawValue();
        uint32 const now = getMSTime();
        std::vector<uint32> spellIds;
        {
            std::lock_guard lock(g_scanMutex);
            ResurrectScan& scan = g_scanCache[key];
            if (scan.spellIds.empty() || getMSTimeDiff(scan.scannedMs, now) > REZ_SPELL_SCAN_TTL_MS)
            {
                scan.spellIds.clear();
                for (auto const& [spellId, playerSpell] : player->GetSpellMap())
                {
                    if (!playerSpell || playerSpell->State == PLAYERSPELL_REMOVED || !playerSpell->Active)
                        continue;
                    SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
                    if (!info || info->IsPassive() || !IsResurrectSpell(info))
                        continue;
                    scan.spellIds.push_back(spellId);
                }
                std::stable_sort(scan.spellIds.begin(), scan.spellIds.end(), [](uint32 lhs, uint32 rhs) {
                    SpellInfo const* left = sSpellMgr->GetSpellInfo(lhs);
                    SpellInfo const* right = sSpellMgr->GetSpellInfo(rhs);
                    bool const leftGated = left && (left->RecoveryTime || left->CategoryRecoveryTime);
                    bool const rightGated = right && (right->RecoveryTime || right->CategoryRecoveryTime);
                    return !leftGated && rightGated;
                });
                scan.scannedMs = now;
            }
            spellIds = scan.spellIds;
        }

        for (uint32 spellId : spellIds)
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
            if (info && !player->HasSpellCooldown(spellId))
                return info;
        }
        return nullptr;
    }

    bool HoldsResurrectOffer(Player* rezzer)
    {
        Group* group = rezzer ? rezzer->GetGroup() : nullptr;
        if (!group)
            return false;
        for (GroupReference const* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (member && member->IsInMap(rezzer) && !member->IsAlive() && member->isResurrectRequestedBy(rezzer->GetGUID()))
                return true;
        }
        return false;
    }

    bool CanRez(Player* player)
    {
        return KnownResurrectSpell(player) != nullptr || HoldsResurrectOffer(player);
    }

    bool CorpseAmongIdleHostiles(Player* corpse)
    {
        std::list<Unit*> hostiles;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(corpse, corpse, REZ_CORPSE_HOSTILE_RADIUS);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(corpse, hostiles, check);
        Cell::VisitObjects(corpse, searcher, REZ_CORPSE_HOSTILE_RADIUS);

        for (Unit* unit : hostiles)
        {
            Creature* creature = unit->ToCreature();
            if (!creature)
                continue;
            if (!creature->IsAlive() || creature->IsInCombat() || creature->IsTotem() || creature->IsCivilian()
                || creature->IsCritter() || creature->IsTrigger() || creature->HasReactState(REACT_PASSIVE)
                || creature->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE | UNIT_FLAG_NOT_SELECTABLE))
                continue;
            if (!creature->IsHostileTo(corpse))
                continue;
            if (CoaDungeon::DcNeverTargetRegistry::IsNeverTarget(corpse->GetMapId(), creature->GetEntry(),
                creature->GetPositionX(), creature->GetPositionY()))
                continue;
            return true;
        }
        return false;
    }

    std::mutex g_clockMutex;
    std::unordered_map<uint64, uint32> g_pendingSince;
}

namespace DcRezParty
{
    bool TryAct(Player* bot)
    {
        if (!bot || !bot->IsAlive() || bot->InBattleground() || bot->GetVehicle())
            return false;

        Group* group = bot->GetGroup();
        if (!group)
            return false;
        Map* map = bot->GetMap();
        if (!map || !map->IsDungeon())
            return false;

        ObjectGuid const leaderGuid = group->GetLeaderGUID();
        if (!ObjectAccessor::FindPlayer(leaderGuid) || !sBotMgr->IsAutoDungeonModeEnabled(leaderGuid))
            return false;

        std::vector<DcRezDecision::Member> members;
        std::vector<Player*> players;
        int botIdx = -1;
        bool anyDead = false;
        bool engaged = false;
        for (GroupReference const* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member->GetMap() != map)
                continue;

            DcRezDecision::Member m{};
            m.isDead = !member->IsAlive();
            m.isBot = sBotMgr->IsBotPlayer(member);
            BotRole const role = m.isBot ? BotAI::GetRole(member->GetGUID()) : BotRole::Dps;
            m.isHealerRole = m.isBot && role == BotRole::Healer;
            m.isTankRole = m.isBot && role == BotRole::Tank;
            m.canRezClass = !m.isDead && CanRez(member);
            m.corpseUnsafe = m.isDead && CorpseAmongIdleHostiles(member);
            m.drivesRun = member->GetGUID() == leaderGuid;
            anyDead = anyDead || m.isDead;
            engaged = engaged || member->IsInCombat();
            if (member == bot)
                botIdx = int(players.size());
            members.push_back(m);
            players.push_back(member);
        }
        if (botIdx < 0)
            return false;

        uint64 const key = leaderGuid.GetRawValue();
        uint32 const now = getMSTime();
        if (!anyDead || engaged)
        {
            std::lock_guard lock(g_clockMutex);
            g_pendingSince.erase(key);
            return false;
        }

        uint32 pendingSince = 0;
        {
            std::lock_guard lock(g_clockMutex);
            uint32& stamp = g_pendingSince[key];
            if (!stamp)
                stamp = now ? now : 1;
            pendingSince = stamp;
        }

        DcRezDecision::Inputs in;
        in.enabled = true;
        in.nowMs = now;
        in.pendingSinceMs = pendingSince;
        in.timeoutMs = REZ_RECOVERY_TIMEOUT_MS;
        in.partyEngaged = false;
        DcRezDecision::Result const verdict = DcRezDecision::Decide(in, members);

        if (verdict.outcome != DcRezDecision::Outcome::Hold)
        {
            // A timed-out recovery keeps its stamp so the group does not restart the 90s budget
            // every tick; any later full recovery (no dead / combat) clears it.
            if (verdict.reason != DcRezDecision::Reason::TimedOut)
            {
                std::lock_guard lock(g_clockMutex);
                g_pendingSince.erase(key);
            }
            return false;
        }

        int targetIdx = -1;
        if (map->IsRaid())
        {
            for (auto const& pair : verdict.pairs)
            {
                if (pair.first == botIdx)
                {
                    targetIdx = pair.second;
                    break;
                }
            }
            if (targetIdx < 0)
                return false;
        }
        else
        {
            if (verdict.rezzerIdx != botIdx || verdict.targetIdx < 0)
                return false;
            targetIdx = verdict.targetIdx;
        }
        if (targetIdx < 0 || targetIdx >= int(players.size()))
            return false;

        Player* target = players[targetIdx];
        if (!target || target->IsAlive() || target->GetMap() != map)
            return false;

        if (target->isResurrectRequestedBy(bot->GetGUID()))
        {
            if (!sBotMgr->IsBotPlayer(target))
                return false;
            target->ResurectUsingRequestData();
            return true;
        }

        SpellInfo const* spell = KnownResurrectSpell(bot);
        if (!spell)
            return HoldsResurrectOffer(bot);

        float const castRange = DcRezDecision::CastRange(REZ_COMFORT_RANGE, spell->GetMaxRange(true, bot));
        float const dist = bot->GetExactDist(target);
        ObjectGuid const targetGuid = target->GetGUID();
        if (dist > castRange || !bot->IsWithinLOSInMap(target))
        {
            BotMovement::Navigate(bot, MoveOwner::Combat, targetGuid.GetRawValue(), target->GetPositionX(),
                target->GetPositionY(), target->GetPositionZ(), REZ_WALK_ACCEPT_RADIUS, nullptr, false, false);
            return true;
        }

        if (bot->IsNonMeleeSpellCast(false))
            return true;

        if (bot->GetShapeshiftForm() != FORM_NONE)
            bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);

        BotMovement::ForceStopOwner(bot, MoveOwner::Combat);
        if (bot->isMoving())
            return true;

        SpellCastResult const cast = bot->CastSpell(target, spell->Id, false);
        if (cast == SPELL_CAST_OK || bot->IsNonMeleeSpellCast(false))
        {
            LOG_INFO("module.coa-playerbots", "DcRezParty: '{}' casts '{}' on '{}'.",
                bot->GetName(), spell->SpellName[0], target->GetName());
            return true;
        }
        return false;
    }
}
