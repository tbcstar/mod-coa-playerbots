#pragma once

#include <cstdint>

// Progress tracking for a battleground stage walk, kept free of any world state so it can be exercised without a server: the stall check is
// the part of the objective lane that failed silently for a whole match, and a check that only a live match can disprove is not a check.
namespace BgStageProgress
{
    struct Tracker
    {
        uint32_t anchorMs = 0;
        float anchorDist = 0.0f;
        uint8_t leg = 0xFF;         // 0xFF: no leg recorded yet
        bool seeded = false;        // separate from anchorMs: a server tick time of 0 is a legal timestamp, and it used to look unset
    };

    // Updates the tracker for one observation of stageDist on leg, and returns true when that stage has not gained gainYard inside windowMs.
    // A leg change only seeds the anchor, so walking from the ramp into the room is never reported as the ramp stalling.
    inline bool Tick(Tracker& tracker, uint8_t leg, float stageDist, uint32_t now, uint32_t windowMs, float gainYard)
    {
        if (tracker.leg != leg)
        {
            tracker.leg = leg;
            tracker.anchorMs = now;
            tracker.anchorDist = stageDist;
            tracker.seeded = true;
            return false;
        }

        if (!tracker.seeded || (now - tracker.anchorMs) < windowMs)
            return false;

        bool const stalled = (tracker.anchorDist - stageDist) < gainYard;
        tracker.anchorMs = now;
        tracker.anchorDist = stageDist;
        return stalled;
    }
}
