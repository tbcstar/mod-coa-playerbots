/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "dungeon/DcSmartRestParty.h"
#include "dungeon/DcSmartRestDecision.h"
#include "BotAI.h"
#include "Config.h"
#include "Group.h"
#include "Log.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "Timer.h"
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
    constexpr uint32 SMART_REST_MAX_MS = 180000;
    constexpr uint32 SMART_REST_REARM_MS = 30000;
    constexpr uint32 SMART_REST_STALE_MS = 600000;

    struct LatchState
    {
        bool latched = false;
        uint32 sinceMs = 0;
        uint32 rearmAtMs = 0;
        uint32 lastEvalMs = 0;
    };

    std::mutex g_latchMutex;
    std::unordered_map<ObjectGuid, LatchState> g_latches;
}

namespace DcSmartRestParty
{
    bool Enabled()
    {
        return sConfigMgr->GetOption<bool>("CoaBots.Dungeon.SmartRest", true);
    }

    bool Update(Player* bot, uint32 now, bool bossPull)
    {
        if (!bot || !bot->IsAlive())
            return false;

        Group* group = bot->GetGroup();
        if (!group)
            return false;

        ObjectGuid const leaderGuid = group->GetLeaderGUID();

        std::lock_guard<std::mutex> lock(g_latchMutex);
        LatchState& state = g_latches[leaderGuid];
        if (state.lastEvalMs != 0 && state.lastEvalMs == now)
            return state.latched;
        if (state.lastEvalMs != 0 && now - state.lastEvalMs > SMART_REST_STALE_MS)
            state = LatchState{};
        state.lastEvalMs = now;

        std::vector<DcSmartRestDecision::Member> members;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || !member->IsAlive() || member->GetMapId() != bot->GetMapId())
                continue;

            DcSmartRestDecision::Member snapshot;
            snapshot.hpPct = member->GetHealthPct();
            snapshot.isManaUser = member->getPowerType() == POWER_MANA && member->GetMaxPower(POWER_MANA) > 0;
            if (snapshot.isManaUser)
                snapshot.manaPct = member->GetPowerPct(POWER_MANA);
            snapshot.isHealer = BotAI::GetRole(member->GetGUID()) == BotRole::Healer;
            members.push_back(snapshot);
        }

        DcSmartRestDecision::Inputs in;
        in.latched = state.latched;
        in.restElapsedMs = state.latched ? now - state.sinceMs : 0;
        in.rearmed = state.rearmAtMs == 0 || int32(now - state.rearmAtMs) >= 0;
        in.hpTriggerPct = sConfigMgr->GetOption<float>("CoaBots.Dungeon.SmartRest.HpTriggerPct", 50.0f);
        in.dpsManaTriggerPct = sConfigMgr->GetOption<float>("CoaBots.Dungeon.SmartRest.DpsManaTriggerPct", 10.0f);
        in.healerManaTriggerPct = sConfigMgr->GetOption<float>("CoaBots.Dungeon.SmartRest.HealerManaTriggerPct", 40.0f);
        in.maxRestMs = SMART_REST_MAX_MS;
        in.bossPull = bossPull;

        DcSmartRestDecision::Result const verdict = DcSmartRestDecision::Decide(in, members);

        if (verdict.latched && !state.latched)
        {
            state.sinceMs = now;
            LOG_DEBUG("module.coa-playerbots", "DcSmartRest: latched -- group led by '{}' rests ({} member(s) below {}).",
                leaderGuid.ToString(), verdict.blockers.size(),
                in.bossPull ? "the boss-pull top-off bar" : "a trigger");
        }
        else if (!verdict.latched && state.latched)
        {
            if (verdict.timedOut)
            {
                state.rearmAtMs = now + SMART_REST_REARM_MS;
                LOG_INFO("module.coa-playerbots", "DcSmartRest: group led by '{}' timed out resting after {} ms, pushing on, re-latch in {} ms.",
                    leaderGuid.ToString(), in.restElapsedMs, SMART_REST_REARM_MS);
            }
            state.sinceMs = 0;
        }
        state.latched = verdict.latched;
        return state.latched;
    }

    bool IsLatched(Group const* group)
    {
        if (!group)
            return false;
        std::lock_guard<std::mutex> lock(g_latchMutex);
        auto it = g_latches.find(group->GetLeaderGUID());
        return it != g_latches.end() && it->second.latched;
    }

    void Forget(Group const* group)
    {
        if (!group)
            return;
        std::lock_guard<std::mutex> lock(g_latchMutex);
        g_latches.erase(group->GetLeaderGUID());
    }
}
