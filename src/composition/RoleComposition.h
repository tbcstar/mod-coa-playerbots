/*
 * BotComposition::Decompose - turn a target companion population plus role floors into the
 * tank / healer / DPS split the deployment should reach.
 *
 * The floors are minima, not a cap on the total: every slot is always assigned to some role,
 * so raising the target to 400 with floors 100/100 yields 100 tanks + 100 healers + 200 DPS.
 * A floor larger than the remaining population is clamped (tank floor first, then healer), and
 * a floor that cannot be met by the available classes must be rolled to the next role by the
 * caller instead of shrinking the population.
 */

#ifndef MOD_COA_PLAYERBOTS_ROLE_COMPOSITION_H
#define MOD_COA_PLAYERBOTS_ROLE_COMPOSITION_H

#include <algorithm>
#include <cstdint>

namespace BotComposition
{
    struct Plan
    {
        uint32_t tanks = 0;
        uint32_t healers = 0;
        uint32_t dps = 0;

        uint32_t Total() const { return tanks + healers + dps; }
    };

    inline Plan Decompose(uint32_t total, uint32_t tankFloor, uint32_t healerFloor)
    {
        Plan plan;
        if (!total)
            return plan;
        plan.tanks = std::min(tankFloor, total);
        plan.healers = std::min(healerFloor, total - plan.tanks);
        plan.dps = total - plan.tanks - plan.healers;
        return plan;
    }
}

#endif
