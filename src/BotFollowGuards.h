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

    Player* ResolveLiveGroupMember(Player* bot, ObjectGuid const& guid);
}

#endif // COA_PLAYERBOTS_BOT_FOLLOW_GUARDS_H
