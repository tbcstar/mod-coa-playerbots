/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef MOD_COA_PLAYERBOTS_DC_REZ_PARTY_H
#define MOD_COA_PLAYERBOTS_DC_REZ_PARTY_H

class Player;

namespace DcRezParty
{
    // Post-combat party resurrection, Dungeon Clear style: one living bot is elected to walk to the corpse and cast
    // its class resurrection, and accepts the offer for bot targets. Returns true while the recovery owns the tick.
    bool TryAct(Player* bot);
}

#endif
