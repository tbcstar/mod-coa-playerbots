/*
 * mod-coa-playerbots
 *
 * Mana policy shared by the data-driven healer engine and the legacy heal
 * fallback. A healer that spends its last mana on an overheal is out of the
 * fight for the rest of the pull: below the critical floor the bot only pays
 * for a heal that saves someone, and otherwise holds the cast so the
 * five-second rule can refill the bar (sustain -- potion and mana ability --
 * has already been tried by CombatUtility before either heal path runs).
 */

#ifndef COA_PLAYERBOTS_BOT_MANA_POLICY_H
#define COA_PLAYERBOTS_BOT_MANA_POLICY_H

#include "Player.h"
#include "engine/AbilityDescriptor.h"
#include "engine/CombatDecisions.h"

namespace BotAI
{
    namespace ManaPolicy
    {
        enum class Tier
        {
            Plenty,
            Conserve,
            Critical
        };

        // A healer's thresholds sit higher than a damage dealer's: the group's survival depends on the
        // healer still having mana when the next pull starts, so it starts conserving earlier.
        inline Tier TierFor(Player* bot, bool healer)
        {
            if (!bot || bot->getPowerType() != POWER_MANA || bot->GetMaxPower(POWER_MANA) == 0)
                return Tier::Plenty;

            float const pct = bot->GetPowerPct(POWER_MANA);
            if (healer)
                return pct < 20.0f ? Tier::Critical : pct < 45.0f ? Tier::Conserve : Tier::Plenty;

            return pct < 12.0f ? Tier::Critical : pct < 25.0f ? Tier::Conserve : Tier::Plenty;
        }

        // Share of the target's maximum health a heal has to restore to be worth the mana at this tier.
        // Plenty returns 0 because the profile's own health thresholds already decide there.
        inline float MinimumDeficitFraction(Tier tier)
        {
            switch (tier)
            {
                case Tier::Conserve: return 0.35f;
                case Tier::Critical: return 0.55f;
                default: return 0.0f;
            }
        }

        // Whether a heal on this target is worth casting at this tier. Used by the legacy heal fallback,
        // which has no ability tags to filter on and only knows the target's current health.
        inline bool WorthHealing(Tier tier, Unit const* target)
        {
            if (!target || !target->IsAlive())
                return false;

            float const floor = MinimumDeficitFraction(tier);
            if (floor <= 0.0f)
                return true;

            float const maxHealth = float(target->GetMaxHealth());
            if (maxHealth <= 0.0f)
                return true;

            float const deficit = maxHealth - float(target->GetHealth());
            return deficit / maxHealth >= floor;
        }

        // Data-driven healer path: same floors as the legacy fallback, plus a danger override for a target that is
        // about to die from burst/ticking damage even while its health bar still looks acceptable.
        inline bool WorthSpending(Tier tier, float deficitFraction, float timeToDieSec, bool lethalBurstIncoming)
        {
            if (tier == Tier::Plenty)
                return true;
            return Decisions::HealMeetsManaTier(deficitFraction, MinimumDeficitFraction(tier), timeToDieSec, lethalBurstIncoming);
        }

        // Ability tags a healer may still spend mana on at this tier. Everything else (buff, totem,
        // damage, filler, offensive cooldown) waits until the bar is back up.
        inline uint32 AllowedTags(Tier tier)
        {
            uint32 const emergency = uint32(AbilityTag::EmergencyHeal);
            uint32 const defensive = uint32(AbilityTag::DefensiveCD);
            uint32 const cleanse = uint32(AbilityTag::Cleanse);

            switch (tier)
            {
                case Tier::Critical:
                    return emergency | defensive | cleanse;
                case Tier::Conserve:
                    return emergency | uint32(AbilityTag::DirectHeal) | uint32(AbilityTag::Shield) | defensive | cleanse;
                default:
                    return ~uint32(0);
            }
        }
    }
}

#endif // COA_PLAYERBOTS_BOT_MANA_POLICY_H
