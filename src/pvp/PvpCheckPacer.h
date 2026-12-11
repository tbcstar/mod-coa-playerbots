/*
 * CoA Playerbots -- world-PvP target scan pacing.
 *
 * The world-PvP pass used to run once per AI tick (100 ms combat / 250 ms idle) for every
 * companion: a 40-yard player search plus a line-of-sight ray for each candidate. It now runs at
 * most once per CheckPacer interval per bot, which is well below CoaBots.Pvp.TargetHoldMs so a
 * held target never lapses between two checks. PvP-flag early-out and the hold logic stay in
 * TryEngageWorldPvpPlayer; this header only carries the "when is the next scan due" decision so
 * the standalone tests in module/tests can exercise it without the game headers.
 */
#ifndef MOD_COA_PLAYERBOTS_PVP_CHECK_PACER_H
#define MOD_COA_PLAYERBOTS_PVP_CHECK_PACER_H

#include <cstdint>

namespace BotPvp
{
    struct CheckPacer
    {
        uint32_t nextCheckMs = 0;

        // True when a scan is due; schedules the next one. A long gap (lag, a taxi flight, the bot
        // re-entering a map) is never skipped: the first call after it always scans.
        bool Due(uint32_t nowMs, uint32_t intervalMs)
        {
            if (nowMs < nextCheckMs)
                return false;
            nextCheckMs = nowMs + intervalMs;
            return true;
        }
    };
}

#endif
