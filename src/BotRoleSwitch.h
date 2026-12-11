#ifndef COA_BOT_ROLE_SWITCH_H
#define COA_BOT_ROLE_SWITCH_H

#include "BotRoleRoster.h"
#include "Define.h"
#include "ObjectGuid.h"

class Player;
class ChatHandler;
class Group;

// Role switching for real-player parties. There is no periodic scan: the one and only trigger is
// a companion joining a group (Group::AddMember -> ScriptMgr::OnGroupAddMember -> the GroupScript
// registered by this module). That event evaluates the party once and, when it is missing a tank
// or healer, switches at most one companion that can actually fill the gap (respec, optional gear
// refit, roster row). The same bot is never switched twice inside the same group: it remembers the
// group guid it was switched in, and that record is cleared when it leaves or the group disbands.
namespace BotRoleSwitch
{
// Called from the GroupScript OnAddMember hook. `guid` is the member that was just added; the
// evaluation starts with it and then looks at the rest of the party (5-man parties only).
void OnGroupMemberAdded(Group* group, ObjectGuid guid);

// Clears the "already switched in this group" record for one member. Deliberately does NOT run a
// replacement evaluation: filling the gap is attempted on the next join, not on every leave.
void OnGroupMemberRemoved(Group* group, ObjectGuid guid);

// Drops every "already switched in this group" record that belongs to the disbanded group.
void OnGroupDisband(Group* group);

// Switches one companion to the requested role. `force` skips the cooldown (the .botcmd role
// switch path uses it for verification). Returns true only when the new spec is active, the
// roster row was written, and the role matches the new spec.
bool TrySwitch(Player* bot, BotRoleRoster::Role target, char const* reason, ChatHandler* feedback = nullptr,
    bool force = false);
}

#endif
