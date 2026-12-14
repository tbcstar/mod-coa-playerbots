// Unit tests for the random-spawn role floors (SpawnRoleFloor.h, header-only, no worldserver).
// Build (from the module directory, on any machine with a C++17 compiler):
//   g++ -std=c++17 -I src tests/spawn_role_floor_tests.cpp -o /tmp/spawn_role_floor_tests
#include "SpawnRoleFloor.h"

#include <cstdio>

namespace
{
    int failures = 0;

    void Check(bool condition, char const* what)
    {
        if (!condition)
        {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
        else
            std::printf("ok:   %s\n", what);
    }

    using BotSpawnRoleFloor::Counters;
    using BotSpawnRoleFloor::Role;
    using BotSpawnRoleFloor::Targets;

    // One pick through the same path BotSpawnRandom::RollSpecForClass walks.
    Role PickOne(Counters& run, Targets const& targets, Role rolled)
    {
        Role const picked = BotSpawnRoleFloor::PickRole(run, targets, rolled);
        BotSpawnRoleFloor::NotePicked(run, picked);
        return picked;
    }
}

int main()
{
    // Targets: floor and percentage combined, capped at half the run.
    Targets const fifty = BotSpawnRoleFloor::ComputeTargets(50, 20.0f, 20.0f, 10, 10);
    Check(fifty.tanks == 10 && fifty.healers == 10, "50 bots at 20% has 10 tank / 10 healer targets");

    Targets const floorWins = BotSpawnRoleFloor::ComputeTargets(50, 0.0f, 0.0f, 10, 10);
    Check(floorWins.tanks == 10 && floorWins.healers == 10, "the configured floor wins over a 0% target");

    Targets const tiny = BotSpawnRoleFloor::ComputeTargets(3, 20.0f, 20.0f, 10, 10);
    Check(tiny.tanks == 1 && tiny.healers == 1, "a 3-bot run caps its targets at half the run");

    Targets const none = BotSpawnRoleFloor::ComputeTargets(0, 20.0f, 20.0f, 10, 10);
    Check(none.tanks == 0 && none.healers == 0, "no run in progress has no targets");

    // A whole 50-bot run: the floors are met and every bot is still accounted for exactly once.
    {
        Counters run;
        run.total = 50;
        Targets const targets = BotSpawnRoleFloor::ComputeTargets(run.total, 20.0f, 20.0f, 10, 10);
        unsigned tanks = 0;
        unsigned healers = 0;
        unsigned dps = 0;
        for (unsigned i = 0; i < run.total; ++i)
        {
            switch (PickOne(run, targets, Role::Dps)) // the roll never gets a chance inside a run
            {
                case Role::Tank: ++tanks; break;
                case Role::Healer: ++healers; break;
                default: ++dps; break;
            }
        }
        Check(tanks == 10, "a 50-bot run ends with the 10 tanks the floor asks for");
        Check(healers == 10, "a 50-bot run ends with the 10 healers the floor asks for");
        Check(dps == 30, "the rest of the run is DPS");
        Check(tanks + healers + dps == 50, "every bot of the run is counted once");
    }

    // Outside a run the historical percentage roll is untouched.
    {
        Counters noRun;
        Targets const targets = BotSpawnRoleFloor::ComputeTargets(noRun.total, 20.0f, 20.0f, 10, 10);
        Check(BotSpawnRoleFloor::PickRole(noRun, targets, Role::Tank) == Role::Tank, "outside a run a tank roll stays a tank");
        Check(BotSpawnRoleFloor::PickRole(noRun, targets, Role::Healer) == Role::Healer, "outside a run a healer roll stays a healer");
        Check(BotSpawnRoleFloor::PickRole(noRun, targets, Role::Dps) == Role::Dps, "outside a run a DPS roll stays a DPS");
        BotSpawnRoleFloor::NotePicked(noRun, Role::Tank);
        Check(noRun.tanks == 0 && noRun.healers == 0, "outside a run nothing is counted");
    }

    // A fallback spec counts as its real role, so the floor stops asking for what the class cannot fill.
    {
        Counters run;
        run.total = 4;
        Targets const targets = BotSpawnRoleFloor::ComputeTargets(run.total, 20.0f, 20.0f, 10, 10);
        Check(targets.tanks == 2 && targets.healers == 2, "a 4-bot run targets 2 tanks and 2 healers");
        BotSpawnRoleFloor::NotePicked(run, Role::Healer); // wanted a tank, spec fell back to a healer
        Check(run.tanks == 0 && run.healers == 1, "the counted role is the spec's real role");
    }

    std::printf(failures ? "\nFAILED (%d)\n" : "\nALL PASSED\n", failures);
    return failures ? 1 : 0;
}
