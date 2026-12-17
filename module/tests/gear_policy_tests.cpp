#include "BotGearPolicy.h"
#include <cassert>
#include <iostream>

int main()
{
    using namespace BotGearPolicy;
    // Usability is required level plus the quality the level allows, and nothing about item level:
    // the item-level ceiling that used to sit here refused every candidate a slot had on this realm
    // and left bots without a piece, so it moved out of the gate and into the outfit target.
    assert(UsableLevel(5, 5, 2));
    assert(!UsableLevel(5, 6, 2));
    assert(!UsableLevel(5, 5, 3));
    assert(!UsableLevel(0, 0, 1));
    assert(!UsableLevel(80, 80, 0));
    for (unsigned level = 1; level <= 80; ++level)
    {
        assert(UsableLevel(level, level, MaxQuality(level)));
        assert(!UsableLevel(level, level + 1, 1));
        assert(!UsableLevel(level, level, MaxQuality(level) + 1));
    }
    assert(MaxItemLevel(60) == 92);
    // A level-60 bot may wear the realm's far-above-curve epics (raw item level 200+): there is no
    // item-level argument left in the gate at all.
    assert(UsableLevel(60, 60, 4));
    assert(PvpPower(101715) == 15);
    assert(PvePower(101615) == 15);
    assert(PvpPower(101615) == 0);
    assert(PvePower(101715) == 0);
    assert(PvpPower(9930957) == 10);

    // Item level is the outfit target's business: how far a piece sits from it, and which of two
    // pieces a slot should take.
    assert(TargetDistance(68.0f, 68.0f) == 0.0f);
    assert(TargetDistance(60.0f, 68.0f) == 8.0f);
    assert(TargetDistance(226.0f, 68.0f) == 158.0f);
    // An empty slot takes any wearable piece, however far above the target (rule: no empty positions).
    assert(PreferredPiece(226.0f, 1.0f, -1.0f, 0.0f, 68.0f));
    // The nearer piece wins even when the far one scores far higher, in either iteration order.
    assert(PreferredPiece(66.0f, 1.0f, 200.0f, 99.0f, 68.0f));
    assert(!PreferredPiece(200.0f, 99.0f, 66.0f, 1.0f, 68.0f));
    // Same distance on both sides of the target: the role/power score decides.
    assert(PreferredPiece(66.0f, 5.0f, 70.0f, 4.0f, 68.0f));
    assert(!PreferredPiece(66.0f, 3.0f, 70.0f, 4.0f, 68.0f));
    // A stronger outfit is never traded down for a nearer target.
    assert(OutfitUpgrade(226.0f, -1.0f));
    assert(OutfitUpgrade(68.0f, 66.0f));
    assert(OutfitUpgrade(66.0f, 66.0f));
    assert(!OutfitUpgrade(66.0f, 226.0f));
    assert(!OutfitUpgrade(200.0f, 226.0f));
    // The one report line: 15 or more above the target, and only then.
    assert(OverTarget(226.0f, 68.0f));
    assert(OverTarget(83.0f, 68.0f));
    assert(!OverTarget(82.0f, 68.0f));
    assert(!OverTarget(68.0f, 68.0f));
    // The empty-slot warning is only honest when nothing in the pool could be worn.
    assert(WarnEmptySlot(false));
    assert(!WarnEmptySlot(true));
    assert(ItemLevelBandCentre(ItemLevelBand{ 64, 68 }) == 66.0f);
    assert(ItemLevelBandCentre(ItemLevelBand{ 132, 136 }) == 134.0f);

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
    std::cout << "Gear policy: usable-level gate, outfit target, fill-first ranking and all 80 level boundaries passed.\n";
}