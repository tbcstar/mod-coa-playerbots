// Standalone check of the Dungeon Clear Smart Rest kernel (DcSmartRestDecision.h), compiled outside the world server.
// Run: cl /std:c++17 /EHsc dc-smart-rest-decision-selftest.cpp ../src/dungeon/DcSmartRestDecision.cpp
#include "../src/dungeon/DcSmartRestDecision.h"

#include <cstdio>
#include <vector>

namespace
{
    using namespace DcSmartRestDecision;

    int failures = 0;

    void Expect(bool ok, char const* what)
    {
        if (!ok)
        {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }

    Member Dps(float hp = 100.0f, float mana = 100.0f)
    {
        Member m;
        m.hpPct = hp;
        m.manaPct = mana;
        m.isManaUser = true;
        return m;
    }

    Member Healer(float hp = 100.0f, float mana = 100.0f)
    {
        Member m = Dps(hp, mana);
        m.isHealer = true;
        return m;
    }

    Member Warrior(float hp = 100.0f)
    {
        Member m;
        m.hpPct = hp;
        return m;
    }
}

int main()
{
    Inputs base;

    // Healthy party stays up.
    {
        Result const r = Decide(base, {Dps(100.0f, 80.0f), Healer(100.0f, 60.0f)});
        Expect(!r.latched && !r.timedOut && r.blockers.empty(), "healthy party does not latch");
    }

    // Empty member list never latches.
    {
        Result const r = Decide(base, {});
        Expect(!r.latched, "empty party does not latch");
    }

    // HP trigger for any role, at the exact boundary: below trigger only.
    {
        Result const r = Decide(base, {Dps(100.0f, 100.0f), Dps(49.9f, 100.0f)});
        Expect(r.latched && r.blockers.size() == 1 && r.blockers[0] == 1, "49.9% hp latches");
        Result const e = Decide(base, {Dps(50.0f, 100.0f)});
        Expect(!e.latched, "50.0% hp does not latch");
    }

    // DPS/tank mana trigger at 10%, healer trigger at 40%.
    {
        Expect(Decide(base, {Dps(100.0f, 9.9f)}).latched, "dps 9.9% mana latches");
        Expect(!Decide(base, {Dps(100.0f, 10.0f)}).latched, "dps 10% mana does not latch");
        Expect(Decide(base, {Healer(100.0f, 39.9f)}).latched, "healer 39.9% mana latches");
        Expect(!Decide(base, {Healer(100.0f, 40.0f)}).latched, "healer 40% mana does not latch");
        Expect(!Decide(base, {Warrior(100.0f)}).latched, "non-mana user never latches on mana");
    }

    // Boss pull raises the entry for mana users to the 90% release bar; health is unchanged.
    {
        Inputs in = base;
        in.bossPull = true;
        Expect(Decide(in, {Dps(100.0f, 89.9f)}).latched, "boss pull latches dps below 90% mana");
        Expect(!Decide(in, {Dps(100.0f, 90.0f), Warrior(90.0f)}).latched, "boss pull does not latch between bars");
        Expect(Decide(in, {Healer(100.0f, 80.0f)}).latched, "boss pull latches healer below 90% mana");
    }

    // Latched: stays resting while anyone is below the release bars (99.5% hp, 90% mana).
    {
        Inputs in = base;
        in.latched = true;
        in.restElapsedMs = 5000;
        Result const r = Decide(in, {Dps(99.4f, 95.0f), Healer(100.0f, 90.0f)});
        Expect(r.latched && r.blockers.size() == 1 && r.blockers[0] == 0, "latched holds while hp below 99.5");
        Result const m = Decide(in, {Dps(100.0f, 89.0f), Warrior(100.0f)});
        Expect(m.latched && m.blockers.size() == 1, "latched holds while mana below 90");
        Result const done = Decide(in, {Dps(99.5f, 90.0f), Healer(100.0f, 90.0f)});
        Expect(!done.latched && done.blockers.empty(), "latched releases at the bars");
    }

    // Latched: timeout failsafe releases regardless of the bars.
    {
        Inputs in = base;
        in.latched = true;
        in.restElapsedMs = 180000;
        in.maxRestMs = 180000;
        Result const r = Decide(in, {Dps(10.0f, 5.0f)});
        Expect(!r.latched && r.timedOut, "timeout releases and flags timedOut");
    }

    // Not latched: the post-timeout cooldown blocks re-latching.
    {
        Inputs in = base;
        in.rearmed = false;
        Result const r = Decide(in, {Dps(10.0f, 5.0f)});
        Expect(!r.latched && r.blockers.empty(), "disarmed latch does not re-latch");
    }

    // Disabled dimensions: a zero hp trigger never latches on health, a zero mana trigger never on mana.
    {
        Inputs in = base;
        in.hpTriggerPct = 0.0f;
        Expect(!Decide(in, {Dps(1.0f, 100.0f)}).latched, "zero hp trigger disables the health entry");
        in = base;
        in.dpsManaTriggerPct = 0.0f;
        Expect(!Decide(in, {Dps(100.0f, 1.0f)}).latched, "zero dps mana trigger disables the mana entry");
    }

    if (failures)
    {
        std::printf("dc-smart-rest-decision selftest: %d FAILED\n", failures);
        return 1;
    }
    std::printf("dc-smart-rest-decision selftest: PASSED\n");
    return 0;
}
