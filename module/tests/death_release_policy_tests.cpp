// Unit tests for the corpse-hold policy (DeathReleasePolicy.h, header-only).
// Build (from the module directory):
//   g++ -std=c++17 -I src tests/death_release_policy_tests.cpp -o /tmp/death_release_policy_tests
#include "DeathReleasePolicy.h"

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

    using BotDeathPolicy::Inputs;

    Inputs Grouped()
    {
        Inputs in;
        in.groupedWithRealPlayer = true;
        in.partyAllDead = false;
        in.releaseTimeoutSec = 300;
        return in;
    }
}

int main()
{
    // 1. A bot grouped with a real player, party still up: never release on its own.
    {
        Inputs in = Grouped();
        in.deadForMs = 0;
        Check(BotDeathPolicy::ShouldHoldCorpse(in), "a grouped bot holds its corpse instead of releasing");
    }

    // 2. No party: the historical self-release stands.
    {
        Inputs in;
        in.groupedWithRealPlayer = false;
        in.partyAllDead = true;
        in.releaseTimeoutSec = 300;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "a bot with no party releases as before");
    }

    // 3. Party wiped (nobody left to resurrect it): release.
    {
        Inputs in = Grouped();
        in.partyAllDead = true;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "a bot whose whole party is dead releases");
    }

    // 4. Safety timeout: a party that survives but never resurrects.
    {
        Inputs in = Grouped();
        in.deadForMs = 299999;
        Check(BotDeathPolicy::ShouldHoldCorpse(in), "the bot still holds one tick before the timeout");
        in.deadForMs = 300000;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "the bot releases once the timeout is reached");
    }

    // 5. Timeout 0 means wait forever.
    {
        Inputs in = Grouped();
        in.releaseTimeoutSec = 0;
        in.deadForMs = 24ull * 60 * 60 * 1000;
        Check(BotDeathPolicy::ShouldHoldCorpse(in), "a 0 timeout holds the corpse even after a day");
    }

    // 6. An explicit operator command releases even a grouped bot.
    {
        Inputs in = Grouped();
        in.explicitRelease = true;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "'.botcmd revive' releases a grouped bot");
    }

    // 7. Explicit release with a 0 timeout too.
    {
        Inputs in = Grouped();
        in.releaseTimeoutSec = 0;
        in.explicitRelease = true;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "an explicit release wins over a 0 timeout");
    }

    // 8. A grouped bot whose party is dead and whose timeout has not elapsed still releases: a wipe
    //    is exactly the case where waiting cannot help.
    {
        Inputs in = Grouped();
        in.partyAllDead = true;
        in.deadForMs = 0;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "a wipe releases immediately, even before the timeout");
    }

    // 9. A dungeon where releasing the spirit revives the bot at the instance start: holding the
    //    corpse would only delay the revive that is already one release away.
    {
        Inputs in = Grouped();
        in.releasesToDungeonStart = true;
        in.deadForMs = 0;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "a dungeon release revives the bot instead of holding");
    }

    // 10. The dungeon revive still applies with a 0 timeout.
    {
        Inputs in = Grouped();
        in.releasesToDungeonStart = true;
        in.releaseTimeoutSec = 0;
        in.deadForMs = 24ull * 60 * 60 * 1000;
        Check(!BotDeathPolicy::ShouldHoldCorpse(in), "a dungeon release wins over a 0 timeout");
    }

    // 11. Outside such a dungeon (open world, raids) the corpse hold is unchanged.
    {
        Inputs in = Grouped();
        in.releasesToDungeonStart = false;
        in.deadForMs = 1000;
        Check(BotDeathPolicy::ShouldHoldCorpse(in), "a graveyard release still holds the corpse for the party");
    }

    std::printf(failures ? "\nFAILED (%d)\n" : "\nALL PASSED\n", failures);
    return failures ? 1 : 0;
}
