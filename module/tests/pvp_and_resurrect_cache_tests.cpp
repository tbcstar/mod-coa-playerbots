/*
 * Standalone coverage for the two pacing/caching helpers added with the FPS pass:
 *  - BotPvp::CheckPacer lowers the world-PvP scan to one pass per interval without skipping a
 *    target after a long gap;
 *  - BotResurrect::SpellCache resolves the resurrection spell only when the bot's spellbook
 *    revision changed, so LearnSpell/RemoveSpell still invalidate it.
 *
 * Build/run (standalone, no game headers): g++ -std=c++17 -O2 -o pvp_and_resurrect_cache_tests
 *   module/tests/pvp_and_resurrect_cache_tests.cpp && ./pvp_and_resurrect_cache_tests
 */
#include "../../src/pvp/PvpCheckPacer.h"
#include "../../src/resurrect/ResurrectSpellCache.h"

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
    // CheckPacer: no scan before the interval, one scan at it, and a long gap is never skipped.
    BotPvp::CheckPacer pacer;
    Require(pacer.Due(1000, 500));
    Require(!pacer.Due(1499, 500));
    Require(pacer.Due(1500, 500));
    Require(!pacer.Due(1999, 500));
    Require(pacer.Due(5000, 500)); // lag / flight resumed: first call scans
    Require(!pacer.Due(5100, 500));

    // SpellCache: steady-state lookups hit the cache; a revision bump re-runs the resolver.
    BotResurrect::SpellCache cache;
    int calls = 0;
    auto findFirst = [&calls]() { ++calls; return uint32_t(1234); };

    Require(cache.Resolve(7, 0, findFirst) == 1234);
    Require(cache.Resolve(7, 0, findFirst) == 1234);
    Require(calls == 1); // same revision: no spell-map walk

    auto findReplacement = [&calls]() { ++calls; return uint32_t(5678); };
    Require(cache.Resolve(7, 1, findReplacement) == 5678); // LearnSpell/RemoveSpell bumped it
    Require(calls == 2);
    Require(cache.Resolve(7, 1, findReplacement) == 5678);
    Require(calls == 2);

    // Per-bot keying and a cached "no resurrection spell" that still invalidates on revision.
    Require(cache.Resolve(8, 0, findFirst) == 1234);
    auto findNone = [&calls]() { ++calls; return uint32_t(0); };
    Require(cache.Resolve(9, 0, findNone) == 0);
    Require(cache.Resolve(9, 0, findNone) == 0);
    Require(calls == 4); // the cached 0 is not re-resolved at the same revision

    cache.Erase(7);
    Require(cache.Resolve(7, 1, findReplacement) == 5678);
    Require(calls == 5);

    std::cout << "pvp_and_resurrect_cache_tests: OK\n";
    return 0;
}


