#ifndef COA_BOT_GEAR_POLICY_H
#define COA_BOT_GEAR_POLICY_H

#include <cstdint>

namespace BotGearPolicy
{
constexpr unsigned MaxItemLevel(unsigned level)
{
    return level <= 10 ? 20 : level <= 20 ? 30 : level <= 30 ? 45 :
        level <= 40 ? 55 : level <= 50 ? 65 : level < 60 ? 75 :
        level <= 60 ? 92 : level <= 70 ? 164 : level < 80 ? 200 : 232;
}

constexpr unsigned MaxQuality(unsigned level)
{
    return level <= 10 ? 2 : level < 60 ? 3 : 4;
}

constexpr bool FitsLevel(unsigned level, unsigned requiredLevel, unsigned itemLevel, unsigned quality)
{
    return level && requiredLevel <= level && itemLevel && itemLevel <= MaxItemLevel(level) &&
        quality >= 1 && quality <= MaxQuality(level);
}

// Bots below this level wear heirlooms only; at the cap they switch to the normal item-level roll.
constexpr unsigned HeirloomLevelCap = 60;

// Heirlooms are the one quality FitsLevel rejects on purpose (MaxQuality stops at rare before the
// cap), so they get their own gate: the item level a heirloom shows is the level-scaled one the core
// computes, never the row's own ItemLevel, and heirloom rows are RequiredLevel 1.
constexpr bool IsHeirloomQuality(unsigned quality)
{
    return quality == 7; // ITEM_QUALITY_HEIRLOOM
}

constexpr bool HeirloomFitsLevel(unsigned level, unsigned requiredLevel)
{
    return level && level < HeirloomLevelCap && requiredLevel <= level;
}

// At the level cap a bot wears tier-one epics. The classic Molten Core tier sits at item level 66,
// so the band is that point plus or minus two; BotGear::AllowedAtLevel enforces it for every level
// 60 gear decision, which is why the pools, the swap check and the strip pass all agree.
constexpr unsigned TierOneItemLevelLow = 64;
constexpr unsigned TierOneItemLevelHigh = 68;
constexpr unsigned TierOneQuality = 4; // ITEM_QUALITY_EPIC

constexpr unsigned PvpPower(unsigned spell)
{
    if (spell >= 101700 && spell <= 101799)
        return spell - 101700;
    return spell == 9930954 ? 5 : spell == 9930955 ? 6 : spell == 9930956 ? 7 : spell == 9930957 ? 10 : 0;
}

constexpr unsigned PvePower(unsigned spell)
{
    return spell >= 101600 && spell <= 101699 ? spell - 101600 : 0;
}
}
#endif
