#include "BotRoleSwitch.h"

#include "BotAI.h"
#include "ClassSpecRoles.h"
#include "BotGear.h"
#include "BotMgr.h"
#include "Chat.h"
#include "Config.h"
#include "Group.h"
#include "Log.h"
#include "Player.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace
{
    std::unordered_map<uint32, std::chrono::steady_clock::time_point> s_nextSwitchAt;
    uint32 s_checkTimer = 0;
    constexpr uint32 CHECK_INTERVAL_MS = 10000;

    bool Capable(uint8 classId, BotRoleRoster::Role role)
    {
        BotRole mapped = BotRole::Dps;
        switch (role)
        {
            case BotRoleRoster::Role::Tank: mapped = BotRole::Tank; break;
            case BotRoleRoster::Role::Healer: mapped = BotRole::Healer; break;
            case BotRoleRoster::Role::Dps: mapped = BotRole::Dps; break;
        }
        return BotAI::FindSpecForRole(classId, mapped) != 0;
    }

    uint32 RoleCount(Group* group, BotRoleRoster::Role role)
    {
        uint32 count = 0;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member)
                continue;
            uint32 memberSpec = member->GetPlayerSetting("core.ascension_active_spec", 0).value;
            BotRoleRoster::Role memberRole = BotRoleRoster::Role::Dps;
            if (!memberSpec)
                continue;
            switch (BotAI::GetRoleForClassSpec(member->getClass(), memberSpec))
            {
                case BotRole::Tank: memberRole = BotRoleRoster::Role::Tank; break;
                case BotRole::Healer: memberRole = BotRoleRoster::Role::Healer; break;
                default: memberRole = BotRoleRoster::Role::Dps; break;
            }
            if (memberRole == role)
                ++count;
        }
        return count;
    }

    bool CooldownElapsed(uint32 guid, uint32 cooldownMs)
    {
        auto it = s_nextSwitchAt.find(guid);
        return it == s_nextSwitchAt.end() || std::chrono::steady_clock::now() >= it->second;
    }
}

namespace BotRoleSwitch
{
bool TrySwitch(Player* bot, BotRoleRoster::Role target, char const* reason, ChatHandler* feedback, bool force)
{
    if (!bot || !bot->IsInWorld())
        return false;
    if (!sBotMgr->IsBotPlayer(bot))
    {
        if (feedback)
            feedback->PSendSysMessage("BotRoleSwitch: refuse '{}': only companions may switch roles.", bot->GetName());
        return false;
    }

    uint32 const guid = bot->GetGUID().GetCounter();
    uint32 const cooldownMs = sConfigMgr->GetOption<uint32>("CoaBots.RoleSwitch.CooldownMs", 120000);
    if (!force && !CooldownElapsed(guid, cooldownMs))
    {
        LOG_DEBUG("module.coa-playerbots", "BotRoleSwitch: '{}' is on cooldown; not switching to {}.", bot->GetName(),
            BotRoleRoster::RoleName(target));
        return false;
    }

    if (bot->IsInCombat())
    {
        LOG_INFO("module.coa-playerbots", "BotRoleSwitch: refuse '{}' -> {}: in combat.", bot->GetName(),
            BotRoleRoster::RoleName(target));
        if (feedback)
            feedback->PSendSysMessage("BotRoleSwitch: '{}' is in combat; no switch.", bot->GetName());
        return false;
    }

    uint8 const classId = bot->getClass();
    if (!Capable(classId, target))
    {
        LOG_INFO("module.coa-playerbots", "BotRoleSwitch: class {} cannot fill role {} ('{}' unchanged).", uint32(classId),
            BotRoleRoster::RoleName(target), bot->GetName());
        if (feedback)
            feedback->PSendSysMessage("BotRoleSwitch: class {} has no {} spec.", uint32(classId),
                BotRoleRoster::RoleName(target));
        return false;
    }

    BotRole targetRole = target == BotRoleRoster::Role::Tank ? BotRole::Tank
        : target == BotRoleRoster::Role::Healer ? BotRole::Healer
        : BotRole::Dps;
    uint32 const newSpec = BotAI::FindSpecForRole(classId, targetRole);
    if (!newSpec)
        return false;

    uint32 const oldSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    BotRoleRoster::Assigned oldAssigned;
    bool const hadAssigned = BotRoleRoster::Find(guid, oldAssigned);

    LOG_INFO("module.coa-playerbots",
        "BotRoleSwitch: '{}' ({}) switching to {} (spec {}), reason '{}'.", bot->GetName(),
        std::string(BotAI::GetSpecName(classId, oldSpec) ? BotAI::GetSpecName(classId, oldSpec) : "unknown"),
        BotRoleRoster::RoleName(target), newSpec, reason);

    auto start = std::chrono::steady_clock::now();
    sBotMgr->LearnSpecialization(guid, newSpec, nullptr);

    uint32 const actualSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    BotRole const actualRole = BotAI::GetRoleForClassSpec(classId, actualSpec);
    bool const ok = actualSpec == newSpec && actualRole == targetRole;

    if (!ok)
    {
        // Roll back so the companion never stays on a half-applied or wrong spec.
        if (oldSpec)
            sBotMgr->LearnSpecialization(guid, oldSpec, nullptr);
        if (hadAssigned)
            BotRoleRoster::Assign(guid, oldAssigned.role, oldAssigned.spec);
        else
            BotRoleRoster::Forget(guid);

        LOG_ERROR("module.coa-playerbots",
            "BotRoleSwitch: switch failed for '{}' (wanted spec {}, got {}); rolled back to spec {}.",
            bot->GetName(), newSpec, actualSpec, oldSpec);
        if (feedback)
            feedback->PSendSysMessage("BotRoleSwitch: switch for '{}' FAILED (wanted spec {}, got {}); rolled back.",
                bot->GetName(), newSpec, actualSpec);
        return false;
    }

    BotRoleRoster::Assign(guid, target, actualSpec);
    s_nextSwitchAt[guid] = std::chrono::steady_clock::now() + std::chrono::milliseconds(cooldownMs);
    BotAI::SetRole(bot->GetGUID(), targetRole);

    if (sConfigMgr->GetOption<bool>("CoaBots.RoleSwitch.GearRefit", true))
        BotGear::Queue(bot);

    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    LOG_INFO("module.coa-playerbots",
        "BotRoleSwitch: '{}' is now {} (spec {}, archived role {}), switch took {} ms.", bot->GetName(),
        BotRoleRoster::RoleName(target), actualSpec, BotRoleRoster::RoleName(target), elapsedMs);
    if (feedback)
        feedback->PSendSysMessage("BotRoleSwitch: '{}' -> {} (spec {}) in {} ms.", bot->GetName(),
            BotRoleRoster::RoleName(target), actualSpec, elapsedMs);
    return true;
}

void Update(uint32 diff)
{
    if (!sConfigMgr->GetOption<bool>("CoaBots.RoleSwitch.Enable", false))
        return;

    s_checkTimer += diff;
    if (s_checkTimer < CHECK_INTERVAL_MS)
        return;
    s_checkTimer = 0;

    bool const onlyRealPlayerGroups = sConfigMgr->GetOption<bool>("CoaBots.RoleSwitch.OnlyRealPlayerGroups", true);
    uint32 const cooldownMs = sConfigMgr->GetOption<uint32>("CoaBots.RoleSwitch.CooldownMs", 120000);
    uint32 const maxSwitchesPerCycle = sConfigMgr->GetOption<uint32>("CoaBots.RoleSwitch.MaxPerCycle", 2);
    uint32 switches = 0;

    std::vector<ObjectGuid> handledGroups;
    for (Player* bot : sBotMgr->GetOnlineBots())
    {
        if (!bot || switches >= maxSwitchesPerCycle)
            break;
        Group* group = bot->GetGroup();
        if (!group)
            continue;
        if (std::find(handledGroups.begin(), handledGroups.end(), group->GetGUID()) != handledGroups.end())
            continue;
        handledGroups.push_back(group->GetGUID());
        if (group->GetMembersCount() >= 5)
            continue;

        if (onlyRealPlayerGroups && !sBotMgr->HasRealPlayerMember(group))
            continue;

        BotRoleRoster::Role missing;
        bool needTank = RoleCount(group, BotRoleRoster::Role::Tank) == 0;
        bool needHealer = RoleCount(group, BotRoleRoster::Role::Healer) == 0;
        if (!needTank && !needHealer)
            continue;
        missing = needTank ? BotRoleRoster::Role::Tank : BotRoleRoster::Role::Healer;

        for (GroupReference* ref = group->GetFirstMember(); ref && switches < maxSwitchesPerCycle; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || !sBotMgr->IsBotPlayer(member) || member->IsInCombat())
                continue;
            uint32 const guid = member->GetGUID().GetCounter();
            if (!CooldownElapsed(guid, cooldownMs))
                continue;
            if (!Capable(member->getClass(), missing))
                continue;
            uint32 const memberSpec = member->GetPlayerSetting("core.ascension_active_spec", 0).value;
            if (BotAI::GetRoleForClassSpec(member->getClass(), memberSpec) ==
                (missing == BotRoleRoster::Role::Tank ? BotRole::Tank : BotRole::Healer))
                continue;

            char reason[64];
            snprintf(reason, sizeof(reason), "party missing %s", BotRoleRoster::RoleName(missing));
            if (TrySwitch(member, missing, reason))
                ++switches;
            break;
        }
    }
}
} // namespace BotRoleSwitch
