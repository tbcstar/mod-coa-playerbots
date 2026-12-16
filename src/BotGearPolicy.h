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

// Level-cap group dressing (BotSpawn::GearUpSixtyBotForGroup): a companion that joins a party wears
// the leader's tier instead of the baseline, so the outfit targets the leader's average item level
// plus GroupGearDeltaLow..GroupGearDeltaHigh -- the same +10..15 the acceptance criterion reads back
// off Player::GetAverageItemLevel(). Bands are measured in that quality-adjusted unit
// (ItemTemplate::GetItemLevelIncludingQuality) rather than the raw ItemLevel the tier-one band uses,
// so an epic compares directly and a rare at a higher raw item level can still sit inside the band.
constexpr unsigned GroupGearDeltaLow = 10;
constexpr unsigned GroupGearDeltaHigh = 15;
constexpr float GroupGearBandHalfWidth = 2.0f;
// Ceiling for a group band, in the same adjusted unit. It is deliberately above MaxItemLevel(60) == 92,
// the tier-one ceiling: that one caps the RAW item level the baseline outfit may use, and a level-60
// epic scores raw minus 13, so a 92 cap tops out at an average of 79 and the +10..15 window becomes
// unreachable for any leader above ~64. The realm's pool does carry RequiredLevel<=60 epics well above
// that (highest raw per averaged slot 104..140 on the 253 test realm), so the group band is allowed to
// ask for them; the tier-one path keeps its own 92 cap.
constexpr unsigned GroupGearMaxItemLevel = 140;

struct ItemLevelBand
{
    unsigned low;
    unsigned high;

    bool Contains(float adjustedItemLevel) const
    {
        return adjustedItemLevel >= float(low) && adjustedItemLevel <= float(high);
    }
};

// Midpoint of the accepted result window: a band that wide keeps every piece within
// GroupGearBandHalfWidth of it, so the average lands inside "leader average + 10..15".
constexpr float GroupGearBandCentre(float leaderAverage)
{
    return leaderAverage + 0.5f * float(GroupGearDeltaLow + GroupGearDeltaHigh);
}

// Band centred on `target`, clamped to what a level-cap item can reach: a target above the ceiling
// collapses onto it instead of producing an empty band (a leader in full high-end gear).
constexpr ItemLevelBand GroupGearBand(float target)
{
    float const ceiling = float(GroupGearMaxItemLevel);
    float const centre = target > ceiling ? ceiling : target < 1.0f ? 1.0f : target;
    float const low = centre - GroupGearBandHalfWidth < 1.0f ? 1.0f : centre - GroupGearBandHalfWidth;
    float const high = centre + GroupGearBandHalfWidth > ceiling ? ceiling : centre + GroupGearBandHalfWidth;
    return ItemLevelBand{ unsigned(low + 0.5f), unsigned(high + 0.5f) };
}

constexpr bool WithinGroupGearTarget(float average, float leaderAverage)
{
    return average >= leaderAverage + float(GroupGearDeltaLow) && average <= leaderAverage + float(GroupGearDeltaHigh);
}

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
