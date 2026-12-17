// Standalone check of the level-cap group band geometry (BotGearPolicy::GroupGearBand*). The band is
// a preference now, not a gate: it is the item level a grouped companion aims for, and nothing is
// refused for leaving it (the fill-first ranking and the no-trade-down rule are pinned in
// tests/bot-gear-fill-first-selftest.cpp). What still needs a guard here is the geometry itself: a
// leader averaging 121.2 asks for band 132-136, a band above the realm's ceiling saturates instead of
// emptying, and the centre the outfit targets is always leader average + 10..15.
// Run: cl /std:c++17 /EHsc bot-gear-band-selftest.cpp
#include "../src/BotGearPolicy.h"

#include <cstdio>

namespace
{
    int failures = 0;

    void Expect(bool ok, char const* what)
    {
        if (!ok)
        {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }

    using BotGearPolicy::ItemLevelBand;
}

int main()
{
    // 1. A leader averaging 121.2 (the production log) produces band 132-136, and the target the outfit
    //    aims for sits inside the +10..15 window the acceptance criterion reads back.
    {
        float const leader = 121.2f;
        ItemLevelBand const band = BotGearPolicy::GroupGearBand(BotGearPolicy::GroupGearBandCentre(leader));
        Expect(band.low == 132 && band.high == 136, "leader 121.2 gives band 132-136");
        Expect(BotGearPolicy::ItemLevelBandCentre(band) == 134.0f, "band centre is the midpoint");
        Expect(!BotGearPolicy::WithinGroupGearTarget(66.0f, leader), "tier-one average is below the group target");
        Expect(BotGearPolicy::WithinGroupGearTarget(BotGearPolicy::ItemLevelBandCentre(band), leader),
            "the band centre is inside the group target window");
    }

    // 2. The band contains its own edges and nothing beyond them: it is a window for ranking, so its
    //    bounds must be exact -- a piece one point outside is simply ranked farther away, never refused.
    {
        ItemLevelBand const band{ 132, 136 };
        Expect(band.Contains(132.0f) && band.Contains(136.0f), "band contains both edges");
        Expect(!band.Contains(131.0f) && !band.Contains(137.0f), "band excludes the points outside it");
    }

    // 3. Above the realm's item-level ceiling the band saturates instead of emptying (a leader in full
    //    high-end gear), and below the floor it clamps to 1: no band is ever inverted or empty.
    {
        ItemLevelBand const saturated = BotGearPolicy::GroupGearBand(BotGearPolicy::GroupGearBandCentre(200.0f));
        Expect(saturated.high == BotGearPolicy::GroupGearMaxItemLevel, "band saturates at the group ceiling");
        Expect(saturated.low <= saturated.high, "saturated band is not inverted");
        ItemLevelBand const low = BotGearPolicy::GroupGearBand(0.0f);
        Expect(low.low == 1 && low.high == 3, "a target below 1 clamps to the item level 1-3 band");
        ItemLevelBand const leaderless = BotGearPolicy::GroupGearBand(BotGearPolicy::GroupGearBandCentre(0.0f));
        Expect(leaderless.low == 11 && leaderless.high == 15, "a leaderless average still asks for an 11-15 band");
        Expect(low.low <= low.high, "floor band is not inverted");
    }

    // 4. IsTierOnePiece still marks the solo outfit target's own pieces: epic quality inside 64-68.
    {
        Expect(BotGearPolicy::IsTierOnePiece(66, 4), "epic at 66 is a tier-one piece");
        Expect(!BotGearPolicy::IsTierOnePiece(66, 3), "rare at 66 is not a tier-one piece");
        Expect(!BotGearPolicy::IsTierOnePiece(70, 4), "epic above the tier-one band is not a tier-one piece");
    }

    // 5. The geometry is pure, so the same results hold at compile time.
    {
        static_assert(BotGearPolicy::ItemLevelBandCentre(ItemLevelBand{ 64, 68 }) == 66.0f);
        static_assert(BotGearPolicy::GroupGearBand(133.7f).low == 132);
        static_assert(BotGearPolicy::GroupGearBand(133.7f).high == 136);
        static_assert(BotGearPolicy::GroupGearBand(400.0f).high == BotGearPolicy::GroupGearMaxItemLevel);
    }

    std::printf("%s failures=%d\n", failures ? "SELFTEST FAILED" : "SELFTEST PASSED", failures);
    return failures;
}