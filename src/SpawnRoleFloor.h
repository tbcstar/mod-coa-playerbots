/*
 * Role floors inside one random-spawn run.
 *
 * A random run rolls every bot's spec independently, so a 50-bot request at 20% tanks has a
 * noticeable chance of landing well under the configured minimum (10+ of 50 is not what a binomial
 * with mean 10 gives you half the time). The operator-facing promise is "this run contains at least
 * MinTankCount tanks and MinHealerCount healers", which needs a running count of the run, not an
 * independent roll per bot.
 *
 * The logic lives in this header so it can be unit tested without the worldserver, the database or
 * the game classes: BotSpawnRandom.cpp feeds it the counters and the config values.
 */

#ifndef MOD_COA_PLAYERBOTS_SPAWN_ROLE_FLOOR_H
#define MOD_COA_PLAYERBOTS_SPAWN_ROLE_FLOOR_H

#include <algorithm>
#include <cstdint>

namespace BotSpawnRoleFloor
{
    enum class Role
    {
        Tank,
        Healer,
        Dps
    };

    struct Counters
    {
        std::uint32_t total = 0;
        std::uint32_t tanks = 0;
        std::uint32_t healers = 0;
    };

    struct Targets
    {
        std::uint32_t tanks = 0;
        std::uint32_t healers = 0;
    };

    // Floor and percentage target for one run, capped at half the run so a tiny request ("spawn me 3
    // bots") does not turn into three tanks. runTotal == 0 means "no run in progress".
    inline Targets ComputeTargets(std::uint32_t runTotal, float tankPct, float healerPct,
        std::uint32_t minTanks, std::uint32_t minHealers)
    {
        Targets targets;
        if (!runTotal)
            return targets;

        std::uint32_t const half = std::max(1u, runTotal / 2);
        std::uint32_t const pctTanks = std::uint32_t(float(runTotal) * tankPct / 100.0f + 0.5f);
        std::uint32_t const pctHealers = std::uint32_t(float(runTotal) * healerPct / 100.0f + 0.5f);
        targets.tanks = std::min(std::max(minTanks, pctTanks), half);
        targets.healers = std::min(std::max(minHealers, pctHealers), half);
        return targets;
    }

    // Which role the next bot of this run should aim for. Inside a run the floors win until they are
    // met and the rest of the run is DPS; outside a run the caller's historical percentage roll stands.
    inline Role PickRole(Counters const& run, Targets const& targets, Role rolled)
    {
        if (!run.total)
            return rolled;
        if (run.tanks < targets.tanks)
            return Role::Tank;
        if (run.healers < targets.healers)
            return Role::Healer;
        return Role::Dps;
    }

    // Counted from the spec that was actually handed out, not from the role that was asked for: the
    // spec lookup falls back to another role when a class has no build for the wanted one, and the
    // floor has to track reality or it will keep targeting a role the class cannot fill.
    inline void NotePicked(Counters& run, Role actual)
    {
        if (!run.total)
            return;
        if (actual == Role::Tank)
            ++run.tanks;
        else if (actual == Role::Healer)
            ++run.healers;
    }
}

#endif
