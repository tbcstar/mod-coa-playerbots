/*
 * When a dead bot should give up its corpse.
 *
 * A bot that dies next to its party used to release and teleport to a graveyard immediately, which
 * pulled it out of the fight and away from the players who were about to resurrect it -- the party
 * then finished the pull a member short, and the bot had to walk back on its own. A grouped bot is
 * expected to lie there and wait for a resurrection, the way a player does.
 *
 * Self-release therefore only happens when nothing is left to wait for: no party at all, a party
 * that is entirely dead (nobody can resurrect it), an explicit operator command, a dungeon where
 * releasing the spirit revives the bot at the instance start (holding the corpse would only delay
 * that revive), or a safety timeout for the case where the party survives but never casts the
 * resurrection (0 means wait forever).
 */

#ifndef MOD_COA_PLAYERBOTS_DEATH_RELEASE_POLICY_H
#define MOD_COA_PLAYERBOTS_DEATH_RELEASE_POLICY_H

#include <cstdint>

namespace BotDeathPolicy
{
    struct Inputs
    {
        bool groupedWithRealPlayer = false; // the bot is in a party that still has a real player
        bool partyAllDead = true;           // every member of that party is dead, so nobody can rez it
        std::uint64_t deadForMs = 0;        // how long it has been dead (or a ghost) already
        std::uint32_t releaseTimeoutSec = 300; // 0 = never release on its own
        bool explicitRelease = false;       // an operator command asked for it
        bool releasesToDungeonStart = false; // releasing revives the bot at the instance start
    };

    // True when the bot must keep lying there instead of releasing.
    inline bool ShouldHoldCorpse(Inputs const& in)
    {
        if (in.explicitRelease)
            return false;
        if (in.releasesToDungeonStart)
            return false;
        if (!in.groupedWithRealPlayer)
            return false;
        if (in.partyAllDead)
            return false;
        if (!in.releaseTimeoutSec)
            return true;
        return in.deadForMs < std::uint64_t(in.releaseTimeoutSec) * 1000ull;
    }
}

#endif
