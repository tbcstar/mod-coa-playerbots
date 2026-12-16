// Standalone check of the battleground stage-progress rule, compiled outside the world server because the rule it replaces shipped silent for a
// whole match and only a live match could ever have shown that. Run: cl /std:c++17 /EHsc bg-stage-selftest.cpp
#include "../src/BgStageProgress.h"

#include <cstdio>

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
}

int main()
{
    using BgStageProgress::Tracker;

    // 1. Walking straight at a fixed speed never reports a stall.
    {
        Tracker t;
        int reports = 0;
        for (uint32_t ms = 0; ms <= 12000; ms += 500)
            reports += BgStageProgress::Tick(t, 2, 53.0f - ms * 0.002f, ms, 3000, 1.0f) ? 1 : 0;
        Expect(reports == 0, "a walk that gains ground must not report");
    }

    // 2. Standing still on one leg reports once per window, not once per tick.
    {
        Tracker t;
        int reports = 0;
        for (uint32_t ms = 0; ms <= 12000; ms += 500)
            reports += BgStageProgress::Tick(t, 2, 53.0f, ms, 3000, 1.0f) ? 1 : 0;
        Expect(reports >= 2, "a motionless leg must report inside twelve seconds");
        Expect(reports <= 5, "a motionless leg must not report on every tick");
    }

    // 3. A leg switch seeds the anchor instead of reporting the previous leg.
    {
        Tracker t;
        BgStageProgress::Tick(t, 0, 4.1f, 0, 3000, 1.0f);
        Expect(!BgStageProgress::Tick(t, 1, 53.0f, 3500, 3000, 1.0f), "a leg switch must not inherit the old stall");
        Expect(!BgStageProgress::Tick(t, 2, 0.0f, 7000, 3000, 1.0f), "arriving at the target must not report");
    }

    // 4. Drifting away from the stage is a stall too.
    {
        Tracker t;
        int reports = 0;
        for (uint32_t ms = 0; ms <= 7000; ms += 500)
            reports += BgStageProgress::Tick(t, 2, 53.0f + ms * 0.001f, ms, 3000, 1.0f) ? 1 : 0;
        Expect(reports >= 1, "walking backwards must report");
    }

    // 5. Progress slower than the contract (0.6 yards per three-second window against a one-yard threshold) is reported: the threshold decides,
    //    not the fact that the distance moved at all.
    {
        Tracker t;
        bool any = false;
        for (uint32_t ms = 0; ms <= 12000; ms += 3000)
            any = any || BgStageProgress::Tick(t, 2, 53.0f - ms * 0.0002f, ms, 3000, 1.0f);
        Expect(any, "gaining less than the threshold per window is reported");
    }

    std::printf("%s failures=%d\n", failures ? "SELFTEST FAILED" : "SELFTEST PASSED", failures);
    return failures;
}
