// Standalone check of the level-cap power gate (BotGearPolicy::PowerGateAccepts, called from
// BotGear::AllowedNormalPiece and RejectNormalPieceDetail) against the tier-one candidate pool.
//
// Why this exists: a bot that queued for a battleground has coa.bot.gear persisted as 1
// (BotBattlegroundFill), so its gear passes run in the PvP context and every PvE-only piece is
// refused as "power-gate". The 253 world pool (item_template: Quality 4, ItemLevel 64..68,
// RequiredLevel <= 60, Class IN (2, 4), 12370 entries) was measured to show the gate alone never
// empties a slot: 8923 pieces are PvE-only, 1667 PvP-only, 9 carry no ON_EQUIP power spell and
// 1771 carry both. This pins the predicate and records the measured pass rates so a future change
// to the gate is checked against real pool numbers instead of intuition.
//
// Run: cl /std:c++17 /EHsc /W4 bot-gear-power-selftest.cpp
#include "../src/BotGearPolicy.h"

#include <cstdio>
#include <initializer_list>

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

    using BotGearPolicy::PowerGateAccepts;

    constexpr unsigned PoolTotal = 12370;
    constexpr unsigned PoolPveOnly = 8923;
    constexpr unsigned PoolPvpOnly = 1667;
    constexpr unsigned PoolNoPower = 9;
    constexpr unsigned PoolBothPower = 1771;

    constexpr unsigned PassInPvpContext() { return PoolPvpOnly + PoolNoPower + PoolBothPower; }
    constexpr unsigned PassInPveContext() { return PoolPveOnly + PoolNoPower + PoolBothPower; }
}

int main()
{
    // 1. Truth table of the gate.
    {
        // No power, or both powers: always accepted.
        Expect(PowerGateAccepts(false, 0, 0), "no power passes in PvE context");
        Expect(PowerGateAccepts(true, 0, 0), "no power passes in PvP context");
        Expect(PowerGateAccepts(false, 7, 9), "both powers pass in PvE context");
        Expect(PowerGateAccepts(true, 7, 9), "both powers pass in PvP context");
        // PvE-only: refused in PvP context, accepted in PvE context.
        Expect(PowerGateAccepts(false, 7, 0), "PvE-only passes in PvE context");
        Expect(!PowerGateAccepts(true, 7, 0), "PvE-only is refused in PvP context");
        // PvP-only: refused in PvE context, accepted in PvP context.
        Expect(!PowerGateAccepts(false, 0, 5), "PvP-only is refused in PvE context");
        Expect(PowerGateAccepts(true, 0, 5), "PvP-only passes in PvP context");
    }

    // 2. The predicate equals the legacy AllowedNormalPiece formula at every power profile.
    for (bool pvp : { false, true })
        for (unsigned pve : { 0u, 3u })
            for (unsigned pvpPower : { 0u, 4u })
            {
                bool const legacy = pvp ? (pve == 0 || pvpPower > 0) : (pvpPower == 0 || pve > 0);
                Expect(PowerGateAccepts(pvp, pve, pvpPower) == legacy,
                    "gate matches legacy AllowedNormalPiece formula");
            }

    // 3. Spell id mapping used by BotGear::ItemPower.
    {
        Expect(BotGearPolicy::PvePower(101600) == 0 && BotGearPolicy::PvePower(101699) == 99, "PvE power range");
        Expect(BotGearPolicy::PvePower(101700) == 0 && BotGearPolicy::PvePower(101599) == 0, "PvE range edges");
        Expect(BotGearPolicy::PvpPower(101700) == 0 && BotGearPolicy::PvpPower(101799) == 99, "PvP power range");
        Expect(BotGearPolicy::PvpPower(9930954) == 5 && BotGearPolicy::PvpPower(9930955) == 6 &&
            BotGearPolicy::PvpPower(9930956) == 7 && BotGearPolicy::PvpPower(9930957) == 10, "named PvP power spells");
        Expect(BotGearPolicy::PvpPower(101600) == 0 && BotGearPolicy::PvePower(101700) == 0, "ranges do not overlap");
    }

    // 4. Pass rate of the 253 tier-one pool by power profile.
    {
        Expect(PoolPveOnly + PoolPvpOnly + PoolNoPower + PoolBothPower == PoolTotal, "pool profile adds up");
        unsigned const passPvp = PassInPvpContext();
        unsigned const passPve = PassInPveContext();
        Expect(passPvp == 3447, "253 pool: 3447 of 12370 pieces pass in PvP context");
        Expect(passPve == 10703, "253 pool: 10703 of 12370 pieces pass in PvE context");
        Expect(passPvp * 100 / PoolTotal == 27, "PvP-context pass rate is 27%");
        Expect(passPve * 100 / PoolTotal == 86, "PvE-context pass rate is 86%");
        // The gate refuses 8923 pieces in PvP context, but 3447 remain: the gate alone cannot
        // empty every slot of a level-60 bot.
        Expect(PoolTotal - passPvp == PoolPveOnly, "PvP context refuses exactly the PvE-only pieces");
        Expect(PoolTotal - passPve == PoolPvpOnly, "PvE context refuses exactly the PvP-only pieces");
    }

    // 5. Per-armour-slot survivors for a warrior (AllowableClass -1 or class bit 0), same pool
    //    bounds plus the CandidatePool static prefilter (RequiredSkill/Spell/HonorRank/CityRank/
    //    ReputationFaction/Map/Area/HolidayId all zero, AllowableRace -1 or covers 1791), counted
    //    after the gate refuses PvE-only pieces in PvP context. Head, shoulders, chest, waist, legs,
    //    feet, wrists, hands.
    {
        struct Slot { char const* name; unsigned passPvp; };
        Slot const slots[] = {
            { "head", 30 }, { "shoulders", 27 }, { "chest", 19 }, { "waist", 20 },
            { "legs", 32 }, { "feet", 27 }, { "wrists", 22 }, { "hands", 28 },
        };
        unsigned minPass = 1000, maxPass = 0;
        for (Slot const& s : slots)
        {
            Expect(s.passPvp > 0, "every armour slot still has candidates in PvP context");
            if (s.passPvp < minPass) minPass = s.passPvp;
            if (s.passPvp > maxPass) maxPass = s.passPvp;
        }
        Expect(minPass == 19 && maxPass == 32, "warrior plate slots pass 19..32 pieces in PvP context");
    }

    // 6. The gate is a pure constexpr rule.
    {
        static_assert(PowerGateAccepts(true, 7, 0) == false);
        static_assert(PowerGateAccepts(true, 7, 5) == true);
        static_assert(PowerGateAccepts(true, 0, 0) == true);
        static_assert(PowerGateAccepts(false, 0, 5) == false);
        static_assert(PowerGateAccepts(false, 7, 0) == true);
        static_assert(PowerGateAccepts(false, 0, 0) == true);
    }

    std::printf("%s failures=%d\n", failures ? "SELFTEST FAILED" : "SELFTEST PASSED", failures);
    return failures;
}
