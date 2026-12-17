// Standalone check of the level-cap item gate that dresses a bot for its group
// (BotGearPolicy::CapAccepts, called from BotGear::RejectDetail). The rule this pins down shipped
// with a group band that replaced the fixed tier-one band instead of sitting above it: a leader
// averaging 121.2 asks for band 132-136, the realm's pool has no piece of it for a fresh bot, and
// the bot ended up with no candidate at all. Run: cl /std:c++17 /EHsc bot-gear-band-selftest.cpp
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

    // Mirrors ItemTemplate::GetItemLevelIncludingQuality: epics and legendaries keep their raw item
    // level, rares lose 13, ordinary/uncommon lose 26.
    float Adjusted(unsigned raw, unsigned quality)
    {
        switch (quality)
        {
            case 2: return raw > 26 ? float(raw - 26) : 1.0f;
            case 3: return raw > 13 ? float(raw - 13) : 1.0f;
            default: return float(raw);
        }
    }
}

int main()
{
    // 1. A leader averaging 121.2 (the production log) produces band 132-136.
    {
        float const leader = 121.2f;
        ItemLevelBand const band = BotGearPolicy::GroupGearBand(BotGearPolicy::GroupGearBandCentre(leader));
        Expect(band.low == 132 && band.high == 136, "leader 121.2 gives band 132-136");
        Expect(!BotGearPolicy::WithinGroupGearTarget(66.0f, leader), "tier-one average is below the group target");
    }

    // 2. A tier-one epic (raw 66, adjusted 66) is still acceptable under that band -- the floor --
    //    and under no band at all. Without the floor a banded bot had zero candidates.
    {
        ItemLevelBand const high{ 132, 136 };
        Expect(BotGearPolicy::CapAccepts(Adjusted(66, 4), 66, 4, &high), "tier-one epic passes under a high group band");
        Expect(BotGearPolicy::CapAccepts(Adjusted(64, 4), 64, 4, &high), "tier-one low edge passes under a high group band");
        Expect(BotGearPolicy::CapAccepts(Adjusted(68, 4), 68, 4, &high), "tier-one high edge passes under a high group band");
        Expect(BotGearPolicy::CapAccepts(Adjusted(66, 4), 66, 4, nullptr), "tier-one epic passes with no band");
        ItemLevelBand const lowBand{ 64, 68 };
        Expect(BotGearPolicy::CapAccepts(Adjusted(66, 4), 66, 4, &lowBand), "tier-one epic passes under a tier-one band");
    }

    // 3. A piece inside the group band passes with the band and only with it.
    {
        ItemLevelBand const band{ 132, 136 };
        Expect(BotGearPolicy::CapAccepts(Adjusted(132, 4), 132, 4, &band), "band epic passes");
        Expect(!BotGearPolicy::CapAccepts(Adjusted(132, 4), 132, 4, nullptr), "band epic does not silently widen the fixed tier-one band");
        Expect(BotGearPolicy::CapAccepts(Adjusted(145, 3), 145, 3, &band), "rare adjusted into the band passes");
        Expect(!BotGearPolicy::CapAccepts(Adjusted(145, 3), 145, 3, nullptr), "rare does not pass the fixed tier-one band");
    }

    // 4. Epics outside both bands are still refused: the floor is the tier-one band, not any epic.
    {
        ItemLevelBand const band{ 132, 136 };
        Expect(!BotGearPolicy::CapAccepts(Adjusted(63, 4), 63, 4, &band), "epic below tier one is refused");
        Expect(!BotGearPolicy::CapAccepts(Adjusted(69, 4), 69, 4, &band), "epic above tier one is refused under a high band");
        Expect(!BotGearPolicy::CapAccepts(Adjusted(100, 4), 100, 4, &band), "epic between tier one and the band is refused");
        Expect(!BotGearPolicy::CapAccepts(Adjusted(100, 4), 100, 4, nullptr), "epic between tier one and the cap is refused with no band");
        ItemLevelBand const mid{ 98, 102 };
        Expect(BotGearPolicy::CapAccepts(Adjusted(100, 4), 100, 4, &mid), "epic inside its own group band passes");
    }

    // 5. Quality is part of the floor: an item in 64-68 that is not epic is not tier-one gear.
    {
        ItemLevelBand const high{ 132, 136 };
        Expect(!BotGearPolicy::CapAccepts(Adjusted(66, 3), 66, 3, &high), "rare at raw 66 is not a tier-one piece");
        Expect(!BotGearPolicy::CapAccepts(Adjusted(66, 2), 66, 2, &high), "uncommon at raw 66 is not a tier-one piece");
        Expect(!BotGearPolicy::CapAccepts(Adjusted(66, 3), 66, 3, nullptr), "rare at raw 66 fails with no band");
        Expect(BotGearPolicy::IsTierOnePiece(66, 4) && !BotGearPolicy::IsTierOnePiece(66, 3), "IsTierOnePiece requires epic quality");
    }

    // 6. The same checks hold at compile time: the gate is a pure constexpr rule.
    {
        constexpr ItemLevelBand band{ 132, 136 };
        static_assert(BotGearPolicy::CapAccepts(66.0f, 66, 4, &band));
        static_assert(!BotGearPolicy::CapAccepts(100.0f, 100, 4, &band));
        static_assert(BotGearPolicy::CapAccepts(132.0f, 132, 4, &band));
        static_assert(!BotGearPolicy::CapAccepts(132.0f, 132, 4, nullptr));
        static_assert(BotGearPolicy::CapAccepts(66.0f, 66, 4, nullptr));
    }

    std::printf("%s failures=%d\n", failures ? "SELFTEST FAILED" : "SELFTEST PASSED", failures);
    return failures;
}
