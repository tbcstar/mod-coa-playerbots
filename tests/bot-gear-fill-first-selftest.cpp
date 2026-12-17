// Standalone check of the fill-first gear rule: no empty equipment slot while the pool has a piece the
// bot may wear, item level only ordering the choice, and a warning only when nothing was wearable at
// all. The production paths are BotGear::RejectDetail (usability), BotGear::ItemLevelTarget (the
// target), BotSpawnRandom::TryEquipBestOf (the pick) and BotSpawnRandom::NoteOverTargetGear (the one
// report line); the model below reproduces the pick with the same predicates in the same order, so a
// change to any of them shows up here.
// Run: cl /std:c++17 /EHsc bot-gear-fill-first-selftest.cpp
#include "../src/BotGearPolicy.h"

#include <cstdio>
#include <utility>
#include <vector>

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

    // What BotGear::RejectDetail plus the power gate accept at the level cap: required level, quality the
    // level allows, and a power context the bot can use. Item level is deliberately absent.
    bool Wearable(unsigned level, unsigned requiredLevel, unsigned quality, bool pvpContext, unsigned pvePower,
        unsigned pvpPower)
    {
        return BotGearPolicy::UsableLevel(level, requiredLevel, quality) &&
            BotGearPolicy::PowerGateAccepts(pvpContext, pvePower, pvpPower);
    }

    struct Candidate
    {
        int entry;
        float adjustedItemLevel;
        float score;
    };

    struct Pick
    {
        int entry = 0; // 0 means "nothing chosen", the slot stays as it is
        float adjustedItemLevel = -1.0f;
        float score = 0.0f;
    };

    // Mirrors TryEquipBestOf: the worn piece seeds the pick (or -1 for an empty slot), every candidate
    // must not be a trade down, and PreferredPiece decides the rest against the outfit target.
    Pick Choose(std::vector<Candidate> const& candidates, float wornAdjustedItemLevel, float wornScore, float target)
    {
        Pick best;
        best.adjustedItemLevel = wornAdjustedItemLevel;
        best.score = wornScore;
        for (Candidate const& candidate : candidates)
        {
            if (!BotGearPolicy::OutfitUpgrade(candidate.adjustedItemLevel, wornAdjustedItemLevel))
                continue;
            if (BotGearPolicy::PreferredPiece(candidate.adjustedItemLevel, candidate.score, best.adjustedItemLevel,
                    best.score, target))
                best = Pick{ candidate.entry, candidate.adjustedItemLevel, candidate.score };
        }
        return best;
    }
}

int main()
{
    // The outfit target a fresh level-60 bot aims for (tier-one centre) and the "far above it" piece the
    // production log reported (raw item level 226 at level 60).
    constexpr float target = 66.0f;
    constexpr unsigned level = 60;

    // (a) Nothing near the target is wearable, only a piece 160 item levels above it: the slot still
    // gets that piece. "No empty positions" outranks "on target" -- and the gate must accept it.
    {
        Expect(Wearable(level, 60, 4, false, 0, 0), "a raw-item-level-226 epic is wearable at 60");
        std::vector<Candidate> const onlyFar = { { 12345, 226.0f, 3.0f } };
        Pick const pick = Choose(onlyFar, -1.0f, 0.0f, target);
        Expect(pick.entry == 12345, "a slot with only a far-above-target piece still takes it");
        Expect(BotGearPolicy::OverTarget(pick.adjustedItemLevel, target), "that piece is reported as over-target");
        Expect(BotGearPolicy::OverTarget(226.0f, target) && !BotGearPolicy::OverTarget(80.0f, target),
            "only 15 or more above the target reports");
    }

    // (b) A near piece and a far-above piece are both wearable: the near one wins, even though the far
    // one scores much higher -- and the outcome does not depend on the order the pool returns them.
    {
        std::vector<Candidate> const nearFirst = { { 100, 68.0f, 1.0f }, { 200, 226.0f, 99.0f } };
        std::vector<Candidate> const farFirst = { { 200, 226.0f, 99.0f }, { 100, 68.0f, 1.0f } };
        Expect(Choose(nearFirst, -1.0f, 0.0f, target).entry == 100, "the near piece wins when it comes first");
        Expect(Choose(farFirst, -1.0f, 0.0f, target).entry == 100, "the near piece wins when it comes second");
    }

    // (c) Nothing in the pool is wearable, so the slot stays empty -- and that is the only case the
    // empty-slot warning may fire for.
    {
        bool const anyWearable = false;
        Expect(BotGearPolicy::WarnEmptySlot(anyWearable), "an empty slot with nothing wearable warns");
        Expect(!BotGearPolicy::WarnEmptySlot(true), "an empty slot with a wearable candidate does not warn");
        // The two refusals that empty a pool at the cap: the item needs a higher character (level 60 bot,
        // level 61 item) and a PvP-only piece in a PvE context. Both are usability, not item level.
        Expect(!Wearable(level, 61, 4, false, 0, 0), "a level-61 item is refused for a level-60 bot");
        Expect(!Wearable(level, 60, 4, false, 0, 5), "a PvP-only piece is refused in PvE");
    }

    // A slot that already wears something stronger is never traded down for a nearer-target piece: the
    // pool's 66 and 68 are both weaker than the worn 226, so the pick is "leave it alone".
    {
        std::vector<Candidate> const tierOnePieces = { { 100, 66.0f, 5.0f }, { 101, 68.0f, 6.0f } };
        Expect(Choose(tierOnePieces, 226.0f, 9.0f, target).entry == 0, "a stronger worn piece is kept");
        // A stronger piece far above the target does not displace a nearer one: an above-target piece is
        // for a slot with nothing closer, which is what the report's rule says and what the warning counts.
        std::vector<Candidate> const farAbove = { { 100, 226.0f, 1.0f } };
        Expect(Choose(farAbove, 68.0f, 9.0f, target).entry == 0, "a far-above piece does not displace a near one");
        // A candidate at the same distance does move the slot when it scores higher ...
        std::vector<Candidate> const sameLevel = { { 100, 68.0f, 12.0f } };
        Expect(Choose(sameLevel, 68.0f, 9.0f, target).entry == 100, "an equally distant higher-scoring piece wins");
        // ... and one farther away does not, which keeps the outfit from drifting off the target.
        Expect(Choose(sameLevel, 66.0f, 9.0f, target).entry == 0, "a farther piece does not displace a near one");
        // The far piece still fills an empty slot, the case the user cares about.
        Expect(Choose(farAbove, -1.0f, 0.0f, target).entry == 100, "the far piece fills an empty slot");
    }

    // An empty slot beats the target: any piece is preferred over "nothing", including a piece below it.
    {
        std::vector<Candidate> const below = { { 100, 40.0f, 1.0f } };
        Expect(Choose(below, -1.0f, 0.0f, target).entry == 100, "an empty slot takes a below-target piece too");
    }

    std::printf("%s failures=%d\n", failures ? "SELFTEST FAILED" : "SELFTEST PASSED", failures);
    return failures;
}