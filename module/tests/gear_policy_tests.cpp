#include "BotGearPolicy.h"
#include <cassert>
#include <iostream>

int main()
{
    using namespace BotGearPolicy;
    assert(!FitsLevel(5, 0, 174, 3));
    assert(!FitsLevel(5, 1, 435, 2));
    assert(FitsLevel(5, 5, 12, 2));
    assert(!FitsLevel(5, 6, 12, 2));
    assert(!FitsLevel(5, 5, 12, 3));
    assert(!FitsLevel(0, 0, 1, 1));
    assert(!FitsLevel(80, 80, 0, 4));
    assert(!FitsLevel(80, 80, 813, 4));
    for (unsigned level = 1; level <= 80; ++level)
    {
        assert(FitsLevel(level, level, MaxItemLevel(level), MaxQuality(level)));
        assert(!FitsLevel(level, level, MaxItemLevel(level) + 1, 1));
        assert(!FitsLevel(level, level + 1, 1, 1));
    }
    assert(MaxItemLevel(60) == 92);
    assert(!FitsLevel(60, 60, 200, 4));
    assert(FitsLevel(60, 60, 92, 4));
    assert(PvpPower(101715) == 15);
    assert(PvePower(101615) == 15);
    assert(PvpPower(101615) == 0);
    assert(PvePower(101715) == 0);
    assert(PvpPower(9930957) == 10);

    // Level-cap group gear: the target is the leader's average item level +10..15, centred between
    // the two edges, clamped to what the realm's item pool can actually reach (MaxItemLevel(60) == 92).
    assert(GroupGearDeltaLow == 10);
    assert(GroupGearDeltaHigh == 15);
    assert(GroupGearBandCentre(10.0f) == 22.5f);
    assert(GroupGearBandCentre(0.0f) == 12.5f);
    assert(GroupGearBandCentre(79.0f) == 91.5f); // above MaxItemLevel: GroupGearBand clamps it
    for (unsigned leader = 1; leader <= 90; ++leader)
    {
        float const leaderAverage = float(leader);
        float const centre = GroupGearBandCentre(leaderAverage);
        assert(centre >= leaderAverage + 10.0f && centre <= leaderAverage + 15.0f);
        assert(WithinGroupGearTarget(leaderAverage + 10.0f, leaderAverage));
        assert(WithinGroupGearTarget(leaderAverage + 15.0f, leaderAverage));
        assert(!WithinGroupGearTarget(leaderAverage + 9.0f, leaderAverage));
        assert(!WithinGroupGearTarget(leaderAverage + 16.0f, leaderAverage));

        // The band that is actually rolled must contain the centre when the pool can reach it, and
        // must never claim a level beyond the group ceiling.
        ItemLevelBand const band = GroupGearBand(centre);
        assert(band.low >= 1 && band.high <= GroupGearMaxItemLevel);
        assert(band.Contains(float(band.low)) && !band.Contains(float(band.low) - 1.0f));
        assert(band.Contains(float(band.high)) && !band.Contains(float(band.high) + 1.0f));
        // The band never exceeds the half-width on either side of the centre that was actually rolled --
        // above the realm's item-level ceiling the centre is clamped, so the band sits under it.
        float const rolledCentre = centre > float(GroupGearMaxItemLevel) ? float(GroupGearMaxItemLevel) : centre;
        assert(float(band.high) <= rolledCentre + GroupGearBandHalfWidth + 0.5f);
        assert(float(band.low) + 0.5f >= rolledCentre - GroupGearBandHalfWidth);
    }

    // A well-geared level-cap leader asks for a band the tier-one ceiling could never reach: the epic
    // quality adjustment is -13, so MaxItemLevel(60) == 92 tops a set out at an average of 79. The group
    // band's own ceiling is higher, and the band a leader at 79 produces sits inside its own window.
    assert(GroupGearMaxItemLevel > MaxItemLevel(HeirloomLevelCap));
    ItemLevelBand const highBand = GroupGearBand(GroupGearBandCentre(79.0f));
    assert(highBand.low >= 89 && highBand.high >= 93 && highBand.high <= 95);
    assert(WithinGroupGearTarget(float(highBand.low), 79.0f));
    assert(WithinGroupGearTarget(float(highBand.high), 79.0f));
    // Above the ceiling the band saturates instead of emptying: the leader's window is now out of reach,
    // and BotSpawn::GearUpSixtyBotForGroup reports that through its WARN rather than silently.
    ItemLevelBand const saturated = GroupGearBand(GroupGearBandCentre(200.0f));
    assert(saturated.high == GroupGearMaxItemLevel);
    assert(!WithinGroupGearTarget(float(saturated.high), 200.0f));
    std::cout << "Gear policy: reported low-level gear regression and all 80 level boundaries passed.\n";
}
