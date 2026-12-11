#ifndef COA_BOT_ROLE_SWITCH_H
#define COA_BOT_ROLE_SWITCH_H

#include "BotRoleRoster.h"
#include "Define.h"

class Player;
class ChatHandler;

// On-demand role switching: when a real player's party is missing a tank or healer, an idle
// companion in that party that can actually fill the role switches its specialization (and
// gear) outside combat. The switch reuses the existing LearnSpecialization path and records the
// new role in coa_bot_role, so login and the rebalance share one source of truth.
namespace BotRoleSwitch
{
void Update(uint32 diff);

// Switches one companion to the requested role. `force` skips the cooldown (the .botcmd role
// switch path uses it for verification). Returns true only when the new spec is active, the
// roster row was written, and the role matches the new spec.
bool TrySwitch(Player* bot, BotRoleRoster::Role target, char const* reason, ChatHandler* feedback = nullptr,
    bool force = false);
}

#endif
