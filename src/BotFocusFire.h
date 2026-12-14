/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3
 * license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#ifndef COA_PLAYERBOTS_BOT_FOCUS_FIRE_H
#define COA_PLAYERBOTS_BOT_FOCUS_FIRE_H

#include <cstddef>
#include <cstdint>
#include <vector>

// Focus fire for grouped damage bots. Player report: "the DPS ones run all over the place; they
// should follow normally and focus the current target". Two decisions live here, both pure so
// they can be tested without a world:
//   * PickFocus -- which enemy the group is on. The leader's own target wins, then the tank's,
//     then whatever most living members are already fighting. Nothing else is a focus: a bot
//     never goes looking for its own fight.
//   * MaySwitchFocus -- a focused bot may always drop a dead/unreachable target, but changing to
//     a merely different one waits out the dwell so a retargeting leader does not make the whole
//     group swing back and forth between two enemies.
// MayRoamAlone is the out-of-combat half: a grouped follower does not wander on its own.
namespace BotFocusFire
{
    struct Candidate
    {
        bool alive = false;
        bool sameMap = true;
        bool leaderPicked = false; // the group leader's current victim / selection
        bool tankPicked = false;   // held by the group's tank
        int votes = 0;             // living group members currently fighting it
    };

    // Index into `candidates` of the group focus, or -1 when the group is not on anything.
    inline int PickFocus(std::vector<Candidate> const& candidates)
    {
        int best = -1;
        int bestRank = -1;
        int bestVotes = 0;
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            Candidate const& c = candidates[i];
            if (!c.alive || !c.sameMap)
                continue;
            if (!c.leaderPicked && !c.tankPicked && c.votes <= 0)
                continue; // nobody in the group is actually on it
            int const votes = c.votes > 3 ? 3 : (c.votes < 0 ? 0 : c.votes);
            int const rank = (c.leaderPicked ? 8 : 0) + (c.tankPicked ? 4 : 0) + votes;
            if (rank > bestRank || (rank == bestRank && c.votes > bestVotes))
            {
                best = static_cast<int>(i);
                bestRank = rank;
                bestVotes = c.votes;
            }
        }
        return best;
    }

    // May the bot stop fighting what it is on and take `proposed` instead?
    inline bool MaySwitchFocus(bool haveCurrent, bool currentValid, bool sameTarget,
                               uint32 nowMs, uint32 currentSinceMs, uint32 minDwellMs)
    {
        if (sameTarget || !haveCurrent || !currentValid)
            return true; // acquiring, keeping, or abandoning a dead/unreachable target
        if (minDwellMs == 0)
            return true;
        return static_cast<uint32>(nowMs - currentSinceMs) >= minDwellMs;
    }

    // A bot that is grouped must not take off on its own out of combat: it follows the leader
    // and waits (own errands, corpse walks, grind scans). The leader of a bot-only party keeps
    // its own open-world life, so the rest of that party has something to follow.
    inline bool MayRoamAlone(bool grouped, bool worldPartyLeader, bool followOnly)
    {
        if (!grouped)
            return true;
        if (worldPartyLeader)
            return true;
        return !followOnly;
    }
}

#endif // COA_PLAYERBOTS_BOT_FOCUS_FIRE_H
