#ifndef COABOTS_BOTPLAYERTARGET_H
#define COABOTS_BOTPLAYERTARGET_H

#include <cmath>

// Pure rules for following the real group leader's selected target.
//
// A party bot does not pick fights of its own; it engages the hostile the leader has
// explicitly selected, even while the leader is still out of combat, and lets go again
// when the leader deselects it (unless the fight has already started). The caller fills
// Selection from the live world; keeping the decision here makes the boundary testable
// without a running server.
namespace BotPlayerTarget
{
struct Selection
{
    bool present = false;
    bool alive = true;
    bool inWorld = true;
    bool sameMap = true;
    bool attackable = true;
    bool hostileToLeader = true;
    bool playerControlled = false;
    float targetToLeaderDistance = -1.0f;
};

inline bool InReach(Selection const& selection, float maxDistance)
{
    if (!std::isfinite(maxDistance) || maxDistance <= 0.0f)
        return false;
    return std::isfinite(selection.targetToLeaderDistance) &&
        selection.targetToLeaderDistance >= 0.0f &&
        selection.targetToLeaderDistance <= maxDistance;
}

// The leader's pick is an engage order only when it is a live, attackable, non-player
// target on the same map, hostile to the leader (a reputation-neutral quest giver the
// leader clicks to talk is not), and reasonably close to the leader. World PvP (players
// and player-owned units) is never started by this path.
inline bool IsEngageOrder(Selection const& selection, float maxDistance)
{
    return selection.present && selection.alive && selection.inWorld && selection.sameMap &&
        selection.attackable && selection.hostileToLeader && !selection.playerControlled &&
        InReach(selection, maxDistance);
}

// Once combat has started the bot finishes the fight; before that, it follows the
// leader's current selection (deselect or switching to another target releases it).
inline bool StillFollowingSelection(bool leaderSelectsThisTarget, bool botInCombat)
{
    return leaderSelectsThisTarget || botInCombat;
}
} // namespace BotPlayerTarget

#endif // COABOTS_BOTPLAYERTARGET_H
