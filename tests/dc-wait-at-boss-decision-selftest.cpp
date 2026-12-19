#include "DcWaitAtBossDecision.h"

#include <cstdio>

namespace
{
    int g_failures = 0;

    void Check(bool condition, char const* label)
    {
        if (!condition)
        {
            ++g_failures;
            std::printf("FAIL: %s\n", label);
        }
    }

    DcWaitAtBossDecision::Inputs Base()
    {
        DcWaitAtBossDecision::Inputs in;
        in.enabled = true;
        in.nextIsBoss = true;
        in.bossGuid = 0x1234;
        return in;
    }
}

int main()
{
    {
        auto in = Base();
        Check(DcWaitAtBossDecision::Decide(in).shouldAutoPause, "enabled boss pause");
    }
    {
        auto in = Base();
        in.enabled = false;
        Check(!DcWaitAtBossDecision::Decide(in).shouldAutoPause, "disabled never pauses");
    }
    {
        auto in = Base();
        in.nextIsBoss = false;
        Check(!DcWaitAtBossDecision::Decide(in).shouldAutoPause, "objectives never pause");
    }
    {
        auto in = Base();
        in.paused = true;
        Check(!DcWaitAtBossDecision::Decide(in).shouldAutoPause, "no pause when already paused");
    }
    {
        auto in = Base();
        in.inCombat = true;
        Check(!DcWaitAtBossDecision::Decide(in).shouldAutoPause, "no pause in combat");
    }
    {
        auto in = Base();
        in.bossGuid = 0;
        Check(!DcWaitAtBossDecision::Decide(in).shouldAutoPause, "no pause without a boss guid");
    }
    {
        auto in = Base();
        in.lastWaitedGuid = in.bossGuid;
        Check(!DcWaitAtBossDecision::Decide(in).shouldAutoPause, "same boss pauses once");
    }
    {
        auto in = Base();
        in.lastWaitedGuid = 0x5678;
        Check(DcWaitAtBossDecision::Decide(in).shouldAutoPause, "a different boss pauses again");
    }
    if (g_failures == 0)
        std::printf("dc-wait-at-boss-decision selftest: PASSED\n");
    return g_failures;
}
