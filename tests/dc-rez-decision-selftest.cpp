// Standalone check of the Dungeon Clear post-combat resurrection kernel (DcRezDecision.h), compiled outside the world server.
// Run: cl /std:c++17 /EHsc dc-rez-decision-selftest.cpp
#include "../src/dungeon/DcRezDecision.h"

#include <cstdio>
#include <vector>

namespace
{
    using namespace DcRezDecision;

    int failures = 0;

    void Expect(bool ok, char const* what)
    {
        if (!ok)
        {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }

    // [0] tank bot (no rez class), [1] priest healer bot, [2] mage dps bot, [3] human dps.
    std::vector<Member> Party()
    {
        Member tank;
        tank.isTankRole = true;
        tank.isBot = true;
        Member healer;
        healer.canRezClass = true;
        healer.isHealerRole = true;
        healer.isBot = true;
        Member mage;
        mage.isBot = true;
        Member human;
        return {tank, healer, mage, human};
    }

    Inputs Base()
    {
        Inputs in;
        in.nowMs = 100000;
        in.pendingSinceMs = 50000;
        in.timeoutMs = 90000;
        return in;
    }
}

int main()
{
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::None && r.reason == Reason::NoDeaths, "no deaths -> None");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        p[2].isDead = true;
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::Hold && r.reason == Reason::Recovering, "dead dps -> Hold/Recovering");
        Expect(r.rezzerIdx == 1 && r.targetIdx == 2, "healer elected, dead dps targeted");
        Expect(r.pairs.size() == 1 && r.pairs[0].first == 1 && r.pairs[0].second == 2, "pairs match election");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        p[0].canRezClass = true;
        p[1].isDead = true;
        p[2].isDead = true;
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::Hold && r.rezzerIdx == 0 && r.targetIdx == 1, "dead healer outranks dead dps");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        p[3].canRezClass = true;
        p[1].isDead = true;
        p[2].isDead = true;
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::Hold && r.reason == Reason::WaitingOnHuman && r.rezzerIdx == 3,
            "human-only rezzer -> WaitingOnHuman");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        for (Member& m : p)
            m.isDead = true;
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::Disable && r.reason == Reason::Wipe, "full wipe -> Disable/Wipe");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        p[1].isDead = true;
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::Disable && r.reason == Reason::NoRezzer, "last rez class dead -> NoRezzer");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        in.nowMs = 100000;
        in.pendingSinceMs = 1000;
        in.timeoutMs = 99000;
        p[2].isDead = true;
        Result r = Decide(in, p);
        Expect(r.outcome == Outcome::Disable && r.reason == Reason::TimedOut, "clock expiry -> Disable/TimedOut");
        in.timeoutMs = 100000;
        r = Decide(in, p);
        Expect(r.outcome == Outcome::Hold, "clock not yet expired -> Hold");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        p[2].isDead = true;
        p[2].corpseUnsafe = true;
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::None && r.reason == Reason::UnsafeStandDown, "unsafe dps corpse -> UnsafeStandDown");

        std::vector<Member> p2 = Party();
        p2[0].canRezClass = true;
        p2[0].isDead = true;
        p2[0].corpseUnsafe = true;
        p2[0].drivesRun = true;
        p2[2].isDead = true;
        Result const r2 = Decide(in, p2);
        Expect(r2.outcome == Outcome::Hold && r2.targetIdx == 0, "dead run owner is never left behind");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        p[0].canRezClass = true;
        Member deadTank;
        deadTank.isTankRole = true;
        deadTank.isBot = true;
        deadTank.isDead = true;
        Member deadDps;
        deadDps.isBot = true;
        deadDps.isDead = true;
        p.push_back(deadTank);
        p.push_back(deadDps);
        Result const r = Decide(in, p);
        Expect(r.outcome == Outcome::Hold && r.reason == Reason::Recovering, "raid hold with pairs");
        Expect(r.pairs.size() == 2, "two rezzers paired with two corpses");
        if (r.pairs.size() == 2)
        {
            Expect(r.pairs[0].first == 1 && r.pairs[0].second == 4, "healer first, tanks targeted before rest");
            Expect(r.pairs[1].first == 0 && r.pairs[1].second == 5, "non-healer rezzer second, rest dps next");
        }
    }
    {
        Expect(CastRange(20.0f, 0.0f) == 20.0f, "no spell range -> comfort range");
        Expect(CastRange(20.0f, 40.0f) == 20.0f, "long spell -> comfort range");
        Expect(CastRange(20.0f, 10.0f) == 8.0f, "short spell -> range - 2");
        Expect(CastRange(20.0f, 4.0f) == 3.0f, "very short spell -> minimum cast range");
    }
    {
        Inputs in = Base();
        std::vector<Member> p = Party();
        in.rezBlocked = true;
        in.blockedSinceMs = 99000;
        in.blockedHoldMaxMs = 10000;
        p[2].isDead = true;
        Result r = Decide(in, p);
        Expect(r.outcome == Outcome::Hold && r.reason == Reason::BlockedWaiting, "blocked instance -> BlockedWaiting");
        in.nowMs = 110000;
        r = Decide(in, p);
        Expect(r.outcome == Outcome::None && r.reason == Reason::BlockedStandDown, "block outlived -> BlockedStandDown");
    }

    std::printf("%s\n", failures ? "dc-rez-decision selftest: FAILED" : "dc-rez-decision selftest: PASSED");
    return failures ? 1 : 0;
}
