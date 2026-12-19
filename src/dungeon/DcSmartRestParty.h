/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef MOD_COA_PLAYERBOTS_DC_SMART_REST_PARTY_H
#define MOD_COA_PLAYERBOTS_DC_SMART_REST_PARTY_H

#include <cstdint>

class Group;
class Player;

namespace DcSmartRestParty
{
    // Dungeon Clear Smart Rest: one party-wide hysteresis latch, keyed on the group leader. The low, role-based
    // trigger starts the rest and the high release bar ends it, with a timeout failsafe and a post-timeout cooldown.
    bool Enabled();
    bool Update(Player* bot, std::uint32_t now, bool bossPull);
    bool IsLatched(Group const* group);
    void Forget(Group const* group);
}

#endif
