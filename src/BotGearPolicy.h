#ifndef COA_BOT_GEAR_POLICY_H
#define COA_BOT_GEAR_POLICY_H

#include <cstdint>

namespace BotGearPolicy
{
// The item level a bot of this level aims for. It used to be a ceiling that refused every piece above
// it; that is gone (see UsableLevel) because this realm's pool carries level-appropriate items far
// above the classic curve, and refusing them left slots empty. What is left is the target: a piece's
// distance from this number orders the candidates for a slot (TargetDistance / PreferredPiece), and
// the group band replaces it at the cap.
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

// The whole usability rule: the bot's level covers the item's RequiredLevel and the outfit at that
// level allows the quality. Item level is deliberately NOT part of it -- a wearer can take a piece
// whose item level is 15 or more above the target, and a slot must never stay empty because only
// such a piece exists (the user's rule: no empty positions, higher is fine).
constexpr bool UsableLevel(unsigned level, unsigned requiredLevel, unsigned quality)
{
    return level && requiredLevel <= level && quality >= 1 && quality <= MaxQuality(level);
}

// Bots below this level wear heirlooms only; at the cap they switch to the normal item-level roll.
constexpr unsigned HeirloomLevelCap = 60;

// Heirlooms are the one quality UsableLevel rejects on purpose (MaxQuality stops at rare before the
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

// At the level cap a bot aims for tier-one epics. The classic Molten Core tier sits at item level 66,
// so the target is that point plus or minus two: BotGear::ItemLevelTarget returns its centre, the
// pool ranks candidates by distance from it and TryEquipBestOf only ever trades a piece up, so the
// outfit converges on tier one without anything being refused for leaving it.
constexpr unsigned TierOneItemLevelLow = 64;
constexpr unsigned TierOneItemLevelHigh = 68;
constexpr unsigned TierOneQuality = 4; // ITEM_QUALITY_EPIC

constexpr bool IsTierOnePiece(unsigned itemLevel, unsigned quality)
{
    return quality == TierOneQuality && itemLevel >= TierOneItemLevelLow && itemLevel <= TierOneItemLevelHigh;
}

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
// the tier-one ceiling: that one caps the RAW item level the baseline outfit may use. Only rare and
// lower qualities are discounted by ItemTemplate::GetItemLevelIncludingQuality (13 off rares, 26 off
// normal/common); epics keep their raw item level, so the tier-one epics stay at 64-68 in both units.
// The realm's pool does carry RequiredLevel<=60 epics well above that (raw item level >100 at level 60
// on the 253 test realm), so the group band is allowed to ask for them. Such a band can easily lie
// above every candidate the pool has for the bot -- that is fine now: the band is the item level the
// group outfit aims for, never a filter, so the bot wears the nearest pieces the pool has and the
// over-target line (OverTarget) says when it ended up far above the player it follows.
constexpr unsigned GroupGearMaxItemLevel = 140;

struct ItemLevelBand
{
    unsigned low;
    unsigned high;

    constexpr bool Contains(float adjustedItemLevel) const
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

// Midpoint of a band, in the same adjusted unit: the item level a grouped companion aims for
// (BotGear::ItemLevelTarget). The band is a preference, not a gate: a piece inside it is what the
// outfit wants, a piece outside it is still worn when it is the nearest the pool has.
constexpr float ItemLevelBandCentre(ItemLevelBand const& band)
{
    return 0.5f * (float(band.low) + float(band.high));
}

// How far a piece sits from that target. A piece above the target and a piece below it at the same
// distance are equally preferred: what the rule asks for is the piece nearest what the leader (or the
// bot itself) wears, not the cheapest one that would keep the average down.
constexpr float TargetDistance(float adjustedItemLevel, float target)
{
    return adjustedItemLevel < target ? target - adjustedItemLevel : adjustedItemLevel - target;
}

// Which of two candidates one slot should end up with: nearer the target wins outright, and the
// caller's role/power score (BotAI::ScoreItemForBot + BotGear::PowerScore) only breaks a tie between
// two pieces the same distance away -- the same jitter-and-score shape the picker used before item
// level entered the comparison. `bestAdjustedItemLevel < 0` means nothing has been chosen yet: any
// piece beats an empty slot, which is the point of ranking at all ("no empty positions").
constexpr bool PreferredPiece(float candidateAdjustedItemLevel, float candidateScore,
    float bestAdjustedItemLevel, float bestScore, float target)
{
    if (bestAdjustedItemLevel < 0.0f)
        return true;
    float const candidateDistance = TargetDistance(candidateAdjustedItemLevel, target);
    float const bestDistance = TargetDistance(bestAdjustedItemLevel, target);
    if (candidateDistance != bestDistance)
        return candidateDistance < bestDistance;
    return candidateScore > bestScore;
}

// A piece the bot already wears is never traded down for a nearer target: the ranking above decides
// which *candidate* fills a slot, this decides whether the slot is re-filled at all. Without it a
// bot whose outfit is already stronger than its target would lose that gear to tier-one pieces the
// moment a pass ran, which is the opposite of "even a much stronger piece is fine".
// `wornAdjustedItemLevel < 0` means the slot is empty or holds a piece the bot may not wear.
constexpr bool OutfitUpgrade(float candidateAdjustedItemLevel, float wornAdjustedItemLevel)
{
    return wornAdjustedItemLevel < 0.0f || candidateAdjustedItemLevel >= wornAdjustedItemLevel;
}

// The one report line a re-dress may write: a worn piece starting this far above the target means the
// pool had nothing nearer and the bot now out-gears the player it follows. Reported once per bot per
// pass, not once per slot (BotSpawnRandom: over-target note).
constexpr float OverTargetReportDelta = 15.0f;

constexpr bool OverTarget(float adjustedItemLevel, float target)
{
    return adjustedItemLevel - target >= OverTargetReportDelta;
}

// "No empty position" is only broken when the pool truly had nothing wearable; the empty-slot warning
// is honest only then, never for a slot that merely had no piece near the target.
constexpr bool WarnEmptySlot(bool anyWearableCandidate)
{
    return !anyWearableCandidate;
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

// The level-cap power gate (BotGear::AllowedNormalPiece / RejectNormalPieceDetail): a piece that
// only carries the other context's power is refused. PvE context (levelling, open world, dungeon)
// refuses PvP-only pieces; PvP context (in a battleground/arena, or the persisted coa.bot.gear flag
// set when a bot joins a battleground queue) refuses PvE-only pieces. A piece with no ON_EQUIP power
// in either list, or with both, always passes.
constexpr bool PowerGateAccepts(bool pvpContext, unsigned pvePower, unsigned pvpPower)
{
    if (pvpContext)
        return pvePower == 0 || pvpPower > 0;
    return pvpPower == 0 || pvePower > 0;
}
}
#endif
