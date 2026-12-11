/*
 * Standalone coverage for BotComposition::Decompose, the split used when a deployment's target
 * population and role floors are turned into tank / healer / DPS counts.
 *
 * Build/run: cl /nologo /EHsc /O2 /std:c++17 /I. role_composition_tests.cpp
 *   /Fe:role_composition_tests.exe && role_composition_tests.exe
 */
#include "../../src/composition/RoleComposition.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace
{
    void Require(bool value)
    {
        if (!value)
            std::abort();
    }
}

int main()
{
    // 50-bot default: floors 10/10 leave 30 DPS and the split always sums to the target.
    {
        BotComposition::Plan const plan = BotComposition::Decompose(50, 10, 10);
        Require(plan.tanks == 10 && plan.healers == 10 && plan.dps == 30 && plan.Total() == 50);
    }

    // 400-bot target with floors 100/100: 100 tanks + 100 healers + 200 DPS.
    {
        BotComposition::Plan const plan = BotComposition::Decompose(400, 100, 100);
        Require(plan.tanks == 100 && plan.healers == 100 && plan.dps == 200 && plan.Total() == 400);
    }

    // A floor larger than the population is clamped, never overshoots, and DPS absorbs the rest.
    {
        BotComposition::Plan const plan = BotComposition::Decompose(30, 40, 40);
        Require(plan.tanks == 30 && plan.healers == 0 && plan.dps == 0 && plan.Total() == 30);
    }
    {
        BotComposition::Plan const plan = BotComposition::Decompose(120, 100, 100);
        Require(plan.tanks == 100 && plan.healers == 20 && plan.dps == 0 && plan.Total() == 120);
    }

    // Zero floors fall back to all DPS; zero total yields an empty plan.
    {
        BotComposition::Plan const plan = BotComposition::Decompose(64, 0, 0);
        Require(plan.tanks == 0 && plan.healers == 0 && plan.dps == 64 && plan.Total() == 64);
    }
    {
        BotComposition::Plan const plan = BotComposition::Decompose(0, 10, 10);
        Require(plan.Total() == 0);
    }

    std::cout << "role_composition_tests: OK\n";
    return 0;
}
