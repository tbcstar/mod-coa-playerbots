#ifndef COA_PLAYERBOTS_BOT_FOLLOW_GUARDS_H
#define COA_PLAYERBOTS_BOT_FOLLOW_GUARDS_H

namespace BotFollowGuards
{
    inline bool IsFollowableTarget(bool targetInWorld, bool targetAlive, unsigned int targetMapId, unsigned int botMapId)
    {
        return targetInWorld && targetAlive && targetMapId == botMapId;
    }
}

#endif // COA_PLAYERBOTS_BOT_FOLLOW_GUARDS_H
