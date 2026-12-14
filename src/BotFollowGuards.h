/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3
 * license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#ifndef COA_PLAYERBOTS_BOT_FOLLOW_GUARDS_H
#define COA_PLAYERBOTS_BOT_FOLLOW_GUARDS_H

class Player;
class ObjectGuid;

namespace BotFollowGuards
{
    inline bool IsFollowableTarget(bool targetInWorld, bool targetAlive, unsigned int targetMapId, unsigned int botMapId)
    {
        return targetInWorld && targetAlive && targetMapId == botMapId;
    }

    inline bool IsFollowableGroupMember(bool isGroupMember, bool resolvedInWorld, bool targetAlive, bool targetIsSelf,
                                        unsigned int targetMapId, unsigned int botMapId)
    {
        return isGroupMember && !targetIsSelf && IsFollowableTarget(resolvedInWorld, targetAlive, targetMapId, botMapId);
    }

    // A movement anchor that comes from a companion rather than from the bot itself: an ally to
    // walk to, or the enemy another group member is already fighting. Player report: "don't let
    // the bots run off at a distance on their own -- sometimes a bot dies at the doorway, ADDs
    // there, and the ones next to me run over to it and the whole party dies there". So a
    // companion-derived anchor is only taken when the companion is alive and at most
    // `maxLeadDistance` yards from the group leader; the bot holds its ground (or walks back to
    // the leader) otherwise. Far regrouping stays an explicit command ("teleport to me").
    struct CompanionAnchor
    {
        bool isSelf = false;           // the bot's own body / the bot's own fight
        bool isLeader = false;         // the bot's own follow leader or its manual commander
        bool isExplicitMode = false;   // a deliberate mode (auto-dungeon, run-to-tank, manual follow)
        bool inWorld = true;
        bool alive = true;
        bool sameMap = true;
        float distanceFromLeader = 0.0f; // yards; only consulted when the three facts above hold
    };

    // `maxLeadDistance <= 0` disables only the range cap; `guardEnabled == false` restores the
    // pre-guard behaviour completely (the rollback switch: every companion anchor is accepted).
    inline bool IsCompanionAnchorAllowed(CompanionAnchor const& anchor, float maxLeadDistance, bool guardEnabled)
    {
        if (anchor.isSelf || anchor.isLeader || anchor.isExplicitMode)
            return true;
        if (!guardEnabled)
            return true;
        if (!anchor.inWorld || !anchor.alive || !anchor.sameMap)
            return false;
        if (maxLeadDistance <= 0.0f)
            return true;
        return anchor.distanceFromLeader <= maxLeadDistance;
    }

    Player* ResolveLiveGroupMember(Player* bot, ObjectGuid const& guid);
}

#endif // COA_PLAYERBOTS_BOT_FOLLOW_GUARDS_H
