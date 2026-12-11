#include "BotCreateLoginGate.h"

#include <cassert>
#include <cstdint>
#include <iostream>

using namespace BotCreateLoginGate;

int main()
{
    // 1. Missing / zero option counts as strict serialisation, never as "unlimited".
    assert(EffectiveConcurrency(0) == 1);
    assert(EffectiveConcurrency(1) == 1);
    assert(EffectiveConcurrency(4) == 4);

    // 2. Idle and nothing queued: the next character may start.
    assert(ShouldStart(0, 1, 0));

    // 3. One burst already in flight: no second one (serialisation, concurrency 1).
    assert(!ShouldStart(1, 1, 0));
    assert(!ShouldStart(2, 1, 0));

    // 4. This is the deadlock window: the previous character's writes are still queued, so the
    //    next create/login must wait even though the in-flight counter is already back to 0.
    assert(!ShouldStart(0, 1, 1));
    assert(!ShouldStart(0, 1, 5));
    assert(!ShouldStart(1, 1, 5));

    // 5. Once the writes landed (settled + queue drained) spawning resumes.
    assert(ShouldStart(0, 1, 0));

    // 6. A raised concurrency only limits how many bursts overlap; it does not wait for the queue.
    assert(ShouldStart(0, 4, 7));
    assert(ShouldStart(3, 4, 0));
    assert(!ShouldStart(4, 4, 0));
    assert(!ShouldStart(4, 4, 9));

    // 7. A 30-bot burst with concurrency 1 never has more than one create/login in flight and
    //    starts every character exactly once.
    uint32_t inFlight = 0;
    uint32_t started = 0;
    uint32_t queueSize = 0;
    for (uint32_t i = 0; i < 30; ++i)
    {
        if (!ShouldStart(inFlight, 1, queueSize))
            continue;

        ++inFlight;
        ++started;
        queueSize = 1; // creation statement queued, login still to come

        // ... first login finishes and the starter-gear writes reach disk.
        queueSize = 0;
        --inFlight;
    }
    assert(started == 30);
    assert(inFlight == 0);

    std::cout << "create_login_gate tests passed\n";
    return 0;
}
