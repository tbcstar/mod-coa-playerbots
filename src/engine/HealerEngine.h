/*
 * mod-coa-playerbots
 *
 * Data-Driven Combat AI Framework: HealerEngine
 */

#ifndef COA_PLAYERBOTS_HEALER_ENGINE_H
#define COA_PLAYERBOTS_HEALER_ENGINE_H

#include "Define.h"
#include "ObjectGuid.h"
#include "engine/CombatResult.h"
#include <utility>
#include <vector>

class Player;

namespace BotAI
{
    struct CombatContext;

    // Read-only telemetry snapshot for the in-combat diagnosis (no behavior change).
    struct HealerCountersSnapshot
    {
        uint64 attempts = 0;           // Execute() calls that reached bot checks
        uint64 reactionGateBusy = 0;   // returned Busy because nextCastAllowedMs had not run out
        uint64 castingHeld = 0;        // returned Busy while a cast was already in progress
        uint64 noActionRetryGate = 0;  // returned NoAction inside the 500 ms no-action window
        uint64 noAction = 0;           // EvaluateBestAction found nothing castable
        uint64 readyToCastRejected = 0; // CombatMovement::ReadyToCast refused (stationary/LOS) then 500 ms retry
        uint64 castIssued = 0;
        uint64 castOk = 0;
        uint64 castFailed = 0;
        uint64 healCasts = 0;          // casts carrying a healing tag
        uint64 healEffective = 0;      // summed forecast.effective of those casts
        uint64 healOverheal = 0;       // summed forecast.overheal of those casts
        std::vector<std::pair<uint32, uint64>> failReasons;
    };

    class HealerEngine
    {
    public:
        // See CombatResult's own comment -- NoAction (no profile, or a profile that found
        // nothing castable) is the caller's signal to fall through to the legacy AI instead of
        // treating the tick as handled; unlike Busy, it must never leave nextCastAllowedMs set
        // (item 1, Phase 2 fixup) -- this engine paces its own re-attempts internally instead
        // (see ForgetBot), invisibly to the caller. `ctx` is built once by the caller and shared
        // with the Utility Layer (item 14).
        static CombatResult Execute(Player* bot, CombatContext const& ctx, uint32 diff, uint32& nextCastAllowedMs);

        // Drops this bot's internal no-action recompute gate -- called on despawn (see
        // BotAI::Forget) so the map doesn't grow across repeated spawn/despawn cycles.
        static void ForgetBot(ObjectGuid botGuid);

        // Telemetry: counters accumulate for the process lifetime; the test harness reads one
        // line per minute while a controlled 60 s group fight runs.
        static HealerCountersSnapshot CounterSnapshot();
        static void ResetCountersForTest();
    };
}

#endif // COA_PLAYERBOTS_HEALER_ENGINE_H
