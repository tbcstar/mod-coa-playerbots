#include "training/TrainingArenaManager.h"
/*
 * mod-coa-playerbots
 *
 * Data-Driven Combat AI Framework: HealerEngine implementation
 */

#include "engine/BotDebugLog.h"
#include "engine/HealerEngine.h"
#include "engine/ActionEvaluator.h"
#include "engine/CastGuard.h"
#include "engine/SpellPredicates.h"
#include "engine/CombatContext.h"
#include "engine/CombatMovement.h"
#include "engine/CombatReservations.h"
#include "engine/BotManaPolicy.h"
#include "engine/HealEvaluator.h"
#include "engine/SpecStrategyRegistry.h"
#include "profiles/ProfileRegistry.h"
#include "BotClassRotations.h"
#include "Log.h"
#include "Player.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "Unit.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace BotAI
{
    namespace
    {
        constexpr uint32 RETRY_GATE_MS = 500;
        constexpr uint32 AI_REACTION_GATE_MS = 150;

        // See DpsEngine.cpp's own comment on this pattern (item 1, Phase 2 fixup).
        std::unordered_map<ObjectGuid, uint32> s_noActionRetryAt;

        // Only these tags represent an actual incoming heal worth coordinating across healers
        // (item 3, Phase 2 fixup) -- a damage spell, buff, utility cast, or offensive cooldown a
        // Healer profile might pick must never fake a heal reservation. Shield is deliberately
        // excluded too: an absorb isn't incoming *healing*, and coordinating shields (if it's
        // ever needed) belongs in its own reservation model, not piggybacked on this one as a
        // fake heal.
        constexpr AbilityTag HEALING_RESERVATION_TAGS =
            AbilityTag::EmergencyHeal | AbilityTag::DirectHeal | AbilityTag::PeriodicHeal | AbilityTag::AoEHeal;

        // Diagnosis-only telemetry (zero behavior change): why does a healer tick (not) cast.
        struct AtomicHealerCounters
        {
            std::atomic<uint64> attempts{0};
            std::atomic<uint64> reactionGateBusy{0};
            std::atomic<uint64> castingHeld{0};
            std::atomic<uint64> noActionRetryGate{0};
            std::atomic<uint64> noAction{0};
            std::atomic<uint64> readyToCastRejected{0};
            std::atomic<uint64> castIssued{0};
            std::atomic<uint64> castOk{0};
            std::atomic<uint64> castFailed{0};
            std::atomic<uint64> healCasts{0};
            std::atomic<uint64> healEffective{0};
            std::atomic<uint64> healOverheal{0};
        };

        AtomicHealerCounters s_healerCounters;
        std::mutex s_healerFailMutex;
        std::unordered_map<uint32, uint64> s_healerFailReasons;
    }

    CombatResult HealerEngine::Execute(Player* bot, CombatContext const& ctx, uint32 diff, uint32& nextCastAllowedMs)
    {
        if (!bot || !bot->IsInWorld() || !bot->IsAlive())
            return CombatResult::NoAction;

        s_healerCounters.attempts.fetch_add(1, std::memory_order_relaxed);

        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        CombatProfile const* profile = ProfileRegistry::FindProfile(bot->getClass(), activeSpec, BotRole::Healer);
        if (!profile)
            return CombatResult::NoAction;

        if (nextCastAllowedMs > diff)
        {
            nextCastAllowedMs -= diff;
            s_healerCounters.reactionGateBusy.fetch_add(1, std::memory_order_relaxed);
            return CombatResult::Busy;
        }
        nextCastAllowedMs = 0;

        // The top-level combat loop owns all preemption decisions before movement.
        if (CastGuard::IsCurrentlyCasting(bot))
        {
            s_healerCounters.castingHeld.fetch_add(1, std::memory_order_relaxed);
            return CombatResult::Busy;
        }

        ObjectGuid botGuid = bot->GetGUID();
        uint32 now = getMSTime();
        auto retryItr = s_noActionRetryAt.find(botGuid);
        if (retryItr != s_noActionRetryAt.end() && now < retryItr->second)
        {
            s_healerCounters.noActionRetryGate.fetch_add(1, std::memory_order_relaxed);
            return CombatResult::NoAction;
        }

        // Mana policy (see engine/BotManaPolicy.h): below the critical floor the healer only pays for a
        // heal that saves someone and otherwise holds the cast, so the five-second rule can refill the
        // bar instead of the bot casting itself dry for an overheal. CombatUtility has already tried the
        // mana ability and the potion before this engine runs.
        ManaPolicy::Tier const manaTier = ManaPolicy::TierFor(bot, true);
        std::vector<AbilityDescriptor> manaFiltered;
        std::vector<AbilityDescriptor> const* usableAbilities = &profile->abilities;
        if (manaTier != ManaPolicy::Tier::Plenty)
        {
            uint32 const allowedTags = ManaPolicy::AllowedTags(manaTier);
            manaFiltered.reserve(profile->abilities.size());
            for (AbilityDescriptor const& ability : profile->abilities)
                if ((uint32(ability.tags) & allowedTags) != 0)
                    manaFiltered.push_back(ability);

            if (manaFiltered.empty())
            {
                s_noActionRetryAt[botGuid] = now + RETRY_GATE_MS;
                s_healerCounters.noAction.fetch_add(1, std::memory_order_relaxed);
                return CombatResult::NoAction;
            }
            usableAbilities = &manaFiltered;
        }

        BotAction action = ActionEvaluator::EvaluateBestAction(ctx, *usableAbilities);
        if (!action.IsValid())
        {
            // NoAction (item 1): nextCastAllowedMs stays untouched -- the caller must be free to
            // try the legacy heal rotation immediately, not wait out a timer this engine set.
            s_noActionRetryAt[botGuid] = now + RETRY_GATE_MS;
            s_healerCounters.noAction.fetch_add(1, std::memory_order_relaxed);
            return CombatResult::NoAction;
        }
        s_noActionRetryAt.erase(botGuid);

        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(action.spellId);
        if (!CombatMovement::ReadyToCast(bot, spellInfo))
        {
            nextCastAllowedMs = RETRY_GATE_MS;
            s_healerCounters.readyToCastRejected.fetch_add(1, std::memory_order_relaxed);
            return CombatResult::Busy;
        }

        // Heal reservation (items 2/3, Phase 2 fixup): only for an action actually tagged as a
        // heal -- a damage/buff/utility/offensive-cooldown pick from a Healer profile must not
        // create a fake reservation. Sized off the winning ability's own tags (EmergencyHeal
        // restores more than an AoEHeal's per-target share), and tied to the spell's real cast
        // time so the reservation's lifetime actually matches how long the heal is in flight
        // (see CombatReservations::ReserveHeal's own comment on the lazy liveness check this
        // feeds -- landed/failed/interrupted/replaced casts all drop it well before any fixed
        // timeout would).
        bool isHealingAction = spellInfo && HasTag(action.tags, HEALING_RESERVATION_TAGS);
        if (isHealingAction)
        {
            // Pure HoTs and script-only heals have no known direct amount to reserve. What is reserved is the part that will land on health
            // (see Decisions::ReservationAmount), not the raw spell amount and not the deficit of this instant.
            Decisions::HealForecast forecast = HealEvaluator::ForecastHeal(bot, action.target, spellInfo);
            s_healerCounters.healCasts.fetch_add(1, std::memory_order_relaxed);
            s_healerCounters.healEffective.fetch_add(forecast.effective, std::memory_order_relaxed);
            s_healerCounters.healOverheal.fetch_add(forecast.overheal, std::memory_order_relaxed);
            uint32 expectedHeal = forecast.amountKnown ? Decisions::ReservationAmount(forecast) : 0;
            uint32 castTimeMs = spellInfo->CalcCastTime(bot);
            if (expectedHeal > 0)
                CombatReservations::ReserveHeal(bot->GetGUID(), action.target->GetGUID(), action.spellId, expectedHeal, castTimeMs);
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CombatAI: bot '{}' reserved ~{} heal on '{}' (spell {}, cast {}ms).",
                bot->GetName(), expectedHeal, action.target->GetName(), action.spellId, castTimeMs);
        }

        CoaTraining::RecordSpellLifecycle(bot, action.target->GetGUID(), action.spellId, "request", 0, false);
        FaceHostileTargetForCast(bot, action.target);
        s_healerCounters.castIssued.fetch_add(1, std::memory_order_relaxed);
        SpellCastResult result = bot->CastSpell(action.target, action.spellId, false);
        CoaTraining::CastResult(bot, action.spellId, uint32(result), action.target);
        if (HasTag(action.tags, AbilityTag::Interrupt))
            CoaTraining::InterruptKick(bot, action.spellId, action.target, uint32(result), "profile interrupt");
        SpecStrategyRegistry::OnActionCastResult(bot, action, result == SPELL_CAST_OK);
        if (result == SPELL_CAST_OK)
        {
            if (HasTag(action.tags, AbilityTag::DefensiveCD))
                ActionEvaluator::NoteDefensiveCast(bot->GetGUID());
            if (action.internalThrottleMs > 0 && action.rootSpellId != 0)
                ActionEvaluator::SetThrottle(bot->GetGUID(), action.rootSpellId, action.internalThrottleMs);

            nextCastAllowedMs = AI_REACTION_GATE_MS;
            s_healerCounters.castOk.fetch_add(1, std::memory_order_relaxed);
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "DataDrivenAI [Healer]: bot '{}' cast '{}' (spell {}) on '{}' [score {:.1f}].",
                bot->GetName(), action.name, action.spellId, action.target->GetName(), action.score);
            return CombatResult::Cast;
        }

        // Didn't actually go out -- no real heal is coming, so don't hold the reservation.
        if (isHealingAction)
            CombatReservations::ClearHealReservation(bot->GetGUID());
        BotAI::HandleSpellCastFailure(bot, action.target, action.spellId, result);
        nextCastAllowedMs = RETRY_GATE_MS;
        s_healerCounters.castFailed.fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(s_healerFailMutex);
            s_healerFailReasons[static_cast<uint32>(result)]++;
        }
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "DataDrivenAI [Healer]: bot '{}' failed '{}' (spell {}) on '{}': result {}.",
            bot->GetName(), action.name, action.spellId, action.target->GetName(), static_cast<uint32>(result));
        return CombatResult::Busy;
    }

    void HealerEngine::ForgetBot(ObjectGuid botGuid)
    {
        s_noActionRetryAt.erase(botGuid);
        SpecStrategyRegistry::ForgetBot(botGuid);
    }

    HealerCountersSnapshot HealerEngine::CounterSnapshot()
    {
        HealerCountersSnapshot snap;
        snap.attempts = s_healerCounters.attempts.load(std::memory_order_relaxed);
        snap.reactionGateBusy = s_healerCounters.reactionGateBusy.load(std::memory_order_relaxed);
        snap.castingHeld = s_healerCounters.castingHeld.load(std::memory_order_relaxed);
        snap.noActionRetryGate = s_healerCounters.noActionRetryGate.load(std::memory_order_relaxed);
        snap.noAction = s_healerCounters.noAction.load(std::memory_order_relaxed);
        snap.readyToCastRejected = s_healerCounters.readyToCastRejected.load(std::memory_order_relaxed);
        snap.castIssued = s_healerCounters.castIssued.load(std::memory_order_relaxed);
        snap.castOk = s_healerCounters.castOk.load(std::memory_order_relaxed);
        snap.castFailed = s_healerCounters.castFailed.load(std::memory_order_relaxed);
        snap.healCasts = s_healerCounters.healCasts.load(std::memory_order_relaxed);
        snap.healEffective = s_healerCounters.healEffective.load(std::memory_order_relaxed);
        snap.healOverheal = s_healerCounters.healOverheal.load(std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(s_healerFailMutex);
            snap.failReasons.assign(s_healerFailReasons.begin(), s_healerFailReasons.end());
        }
        std::sort(snap.failReasons.begin(), snap.failReasons.end(),
            [](auto const& a, auto const& b) { return a.second > b.second; });
        return snap;
    }

    void HealerEngine::ResetCountersForTest()
    {
        s_healerCounters.attempts.store(0, std::memory_order_relaxed);
        s_healerCounters.reactionGateBusy.store(0, std::memory_order_relaxed);
        s_healerCounters.castingHeld.store(0, std::memory_order_relaxed);
        s_healerCounters.noActionRetryGate.store(0, std::memory_order_relaxed);
        s_healerCounters.noAction.store(0, std::memory_order_relaxed);
        s_healerCounters.readyToCastRejected.store(0, std::memory_order_relaxed);
        s_healerCounters.castIssued.store(0, std::memory_order_relaxed);
        s_healerCounters.castOk.store(0, std::memory_order_relaxed);
        s_healerCounters.castFailed.store(0, std::memory_order_relaxed);
        s_healerCounters.healCasts.store(0, std::memory_order_relaxed);
        s_healerCounters.healEffective.store(0, std::memory_order_relaxed);
        s_healerCounters.healOverheal.store(0, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(s_healerFailMutex);
        s_healerFailReasons.clear();
    }
}
