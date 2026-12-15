#include "BotRoleSwitch.h"
#include "BotStrings.h"
#include "BotSpawnRandom.h"

#include "BotAI.h"
#include "ClassSpecRoles.h"
#include "BotGear.h"
#include "BotMgr.h"
#include "Chat.h"
#include "Config.h"
#include "Group.h"
#include "GroupScript.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <unordered_map>

namespace
{
    std::unordered_map<uint32, std::chrono::steady_clock::time_point> s_nextSwitchAt;
    // Bot guid -> group guid counter it has already been switched in. This is the idempotence
    // record: one switch (and at most one gear refit) per bot per group, cleared on leave/disband.
    std::unordered_map<uint32, uint32> s_lastSwitchGroup;

    bool Capable(uint8 classId, BotRoleRoster::Role role)
    {
        // An excluded class must not be handed a role either: the roster would then keep asking for
        // a companion that must never enter the pool again.
        if (BotSpawn::IsClassExcluded(classId))
            return false;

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

    bool AlreadySwitchedInGroup(uint32 botGuid, Group* group)
    {
        auto it = s_lastSwitchGroup.find(botGuid);
        return it != s_lastSwitchGroup.end() && it->second == group->GetGUID().GetCounter();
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
            feedback->PSendSysMessage(BotStrings::Tr("BotRoleSwitch: refuse '{}': only companions may switch roles."), bot->GetName());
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
            feedback->PSendSysMessage(BotStrings::Tr("BotRoleSwitch: '{}' is in combat; no switch."), bot->GetName());
        return false;
    }

    uint8 const classId = bot->getClass();
    if (!Capable(classId, target))
    {
        LOG_INFO("module.coa-playerbots", "BotRoleSwitch: class {} cannot fill role {} ('{}' unchanged).", uint32(classId),
            BotRoleRoster::RoleName(target), bot->GetName());
        if (feedback)
            feedback->PSendSysMessage(BotStrings::Tr("BotRoleSwitch: class {} has no {} spec."), uint32(classId),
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
            feedback->PSendSysMessage(BotStrings::Tr("BotRoleSwitch: switch for '{}' FAILED (wanted spec {}, got {}); rolled back."),
                bot->GetName(), newSpec, actualSpec);
        return false;
    }

    BotRoleRoster::Assign(guid, target, actualSpec);
    s_nextSwitchAt[guid] = std::chrono::steady_clock::now() + std::chrono::milliseconds(cooldownMs);
    BotAI::SetRole(bot->GetGUID(), targetRole);

    // Remember which group this switch belongs to: the join hook never switches the same bot
    // twice inside one group, and a fresh group (or rejoining after leaving) starts a new record.
    if (Group* currentGroup = bot->GetGroup())
        s_lastSwitchGroup[guid] = currentGroup->GetGUID().GetCounter();
    else
        s_lastSwitchGroup.erase(guid);

    if (sConfigMgr->GetOption<bool>("CoaBots.RoleSwitch.GearRefit", false))
        BotGear::Queue(bot);

    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    LOG_INFO("module.coa-playerbots",
        "BotRoleSwitch: '{}' is now {} (spec {}, archived role {}), switch took {} ms.", bot->GetName(),
        BotRoleRoster::RoleName(target), actualSpec, BotRoleRoster::RoleName(target), elapsedMs);
    if (feedback)
        feedback->PSendSysMessage(BotStrings::Tr("BotRoleSwitch: '{}' -> {} (spec {}) in {} ms."), bot->GetName(),
            BotRoleRoster::RoleName(target), actualSpec, elapsedMs);
    return true;
}

void OnGroupMemberAdded(Group* group, ObjectGuid memberGuid)
{
    if (!group)
        return;
    if (!sConfigMgr->GetOption<bool>("CoaBots.RoleSwitch.Enable", false))
        return;
    if (!sConfigMgr->GetOption<bool>("CoaBots.RoleSwitch.OnGroupJoin", true))
        return;

    // Battleground/Battlefield raids are filled by their own machinery; they are not the
    // player-party composition this feature exists for. Raids (>5) are out of scope too.
    if (group->isBGGroup() || group->isBFGroup() || group->isRaidGroup())
        return;
    if (group->GetMembersCount() > 5)
        return;

    bool const onlyRealPlayerGroups = sConfigMgr->GetOption<bool>("CoaBots.RoleSwitch.OnlyRealPlayerGroups", true);
    if (onlyRealPlayerGroups && !sBotMgr->HasRealPlayerMember(group))
        return;

    bool const needTank = RoleCount(group, BotRoleRoster::Role::Tank) == 0;
    bool const needHealer = RoleCount(group, BotRoleRoster::Role::Healer) == 0;
    if (!needTank && !needHealer)
        return;

    BotRoleRoster::Role const missing = needTank ? BotRoleRoster::Role::Tank : BotRoleRoster::Role::Healer;
    uint32 const cooldownMs = sConfigMgr->GetOption<uint32>("CoaBots.RoleSwitch.CooldownMs", 120000);

    auto attempt = [&](Player* member) -> bool
    {
        if (!member || !member->IsInWorld() || !sBotMgr->IsBotPlayer(member))
            return false;
        uint32 const botGuid = member->GetGUID().GetCounter();
        if (AlreadySwitchedInGroup(botGuid, group))
            return false;
        if (!CooldownElapsed(botGuid, cooldownMs))
            return false;
        if (member->IsInCombat())
        {
            // Deliberate: no retry once the fight ends (that would need a periodic scan). The
            // next join -- or a manual role switch -- is the recovery path.
            LOG_INFO("module.coa-playerbots",
                "BotRoleSwitch: '{}' joined a party missing {} while in combat; skipping the join switch (no retry until the next join).",
                member->GetName(), BotRoleRoster::RoleName(missing));
            return false;
        }
        if (!Capable(member->getClass(), missing))
            return false;
        uint32 const memberSpec = member->GetPlayerSetting("core.ascension_active_spec", 0).value;
        BotRole const missingRole = missing == BotRoleRoster::Role::Tank ? BotRole::Tank : BotRole::Healer;
        if (BotAI::GetRoleForClassSpec(member->getClass(), memberSpec) == missingRole)
            return false;

        char reason[64];
        snprintf(reason, sizeof(reason), "party missing %s on join", BotRoleRoster::RoleName(missing));
        return TrySwitch(member, missing, reason);
    };

    // Start with the member that just joined; then look at the party it joined. At most one
    // switch happens per join event (the next join re-evaluates, and idempotence blocks repeats).
    if (Player* added = ObjectAccessor::FindPlayer(memberGuid))
        if (attempt(added))
            return;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        if (attempt(ref->GetSource()))
            return;
}

void OnGroupMemberRemoved(Group* /*group*/, ObjectGuid memberGuid)
{
    s_lastSwitchGroup.erase(memberGuid.GetCounter());
}

void OnGroupDisband(Group* group)
{
    if (!group)
        return;
    uint32 const groupGuid = group->GetGUID().GetCounter();
    for (auto it = s_lastSwitchGroup.begin(); it != s_lastSwitchGroup.end();)
        it = it->second == groupGuid ? s_lastSwitchGroup.erase(it) : std::next(it);
}
} // namespace BotRoleSwitch

class CoaBotRoleSwitchScript : public GroupScript
{
public:
    CoaBotRoleSwitchScript() : GroupScript("CoaBotRoleSwitch") { }

    void OnAddMember(Group* group, ObjectGuid guid) override
    {
        BotRoleSwitch::OnGroupMemberAdded(group, guid);
    }

    void OnRemoveMember(Group* group, ObjectGuid guid, RemoveMethod /*method*/, ObjectGuid /*kicker*/,
        char const* /*reason*/) override
    {
        BotRoleSwitch::OnGroupMemberRemoved(group, guid);
    }

    void OnDisband(Group* group) override
    {
        BotRoleSwitch::OnGroupDisband(group);
    }
};

void AddSC_coa_bot_role_switch_script()
{
    new CoaBotRoleSwitchScript();
}
