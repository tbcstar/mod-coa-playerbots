#ifndef COA_BOT_ROLE_ROSTER_H
#define COA_BOT_ROLE_ROSTER_H

#include "BotRoleRosterPlan.h"
#include "Define.h"
#include <string>
#include <utility>
#include <vector>

class Player;
class ChatHandler;

// Persistent role/spec assignment for the companion roster (characters database,
// table coa_bot_role). The row is the single source of truth for "which role does this
// companion play": login spec selection reads it before the population weighting, and the
// on-demand role switch writes it after a successful switch. Deleting the table (or a row)
// falls back to the old population behaviour, so a rebalance can be rolled back by a single
// DELETE.
namespace BotRoleRoster
{
struct Assigned
{
    Role role = Role::Dps;
    uint32 spec = 0;
};

// Table availability. The roster table is an optimisation/assignment store, never a hard
// requirement: a read-only database disables it for the session and is reported once.
bool Ready();

bool Find(uint32 botGuid, Assigned& out);
bool Assign(uint32 botGuid, Role role, uint32 spec, uint32 batchTag = 0);
void Forget(uint32 botGuid);
uint32 CachedCount(Role role);

// Whole table, for the .botcmd roles report.
std::vector<std::pair<uint32, Assigned>> LoadAll();
}

#endif
