/*
 * Standalone coverage for the on-demand-population state machine (src/lazy/LazyDemand.h):
 * resident/on-demand mode selection, the one-shot wait notification, demand deduplication and
 * the pull-size clamps (including the "pool already at the hard cap" boundary).
 *
 * Build/run: cl /nologo /EHsc /O2 /std:c++17 /I. lazy_demand_tests.cpp
 *   /Fe:lazy_demand_tests.exe && lazy_demand_tests.exe
 */
#include "../../src/lazy/LazyDemand.h"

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
} // namespace

int main()
{
    using namespace BotLazy;

    // TargetOnline == 0 is the on-demand deployment; any positive target keeps the old resident
    // roster behaviour, including the 50 the test server still uses.
    {
        Require(ModeForTargetOnline(0) == Mode::OnDemand);
        Require(ModeForTargetOnline(1) == Mode::Resident);
        Require(ModeForTargetOnline(50) == Mode::Resident);
        Require(ModeForTargetOnline(400) == Mode::Resident);
    }

    // A single queue wait notifies exactly once, at the configured mark, and clearing the wait
    // (queue left / group formed / instance entered) starts a fresh wait afterwards.
    {
        WaitLedger ledger;
        Require(!ledger.Tracking(7));
        Require(!ledger.Tick(7, 30000, 60000)); // 30 s
        Require(ledger.Tracking(7));
        Require(ledger.Waited(7) == 30000);
        Require(!ledger.Reached(7, 60000));
        Require(ledger.Tick(7, 30000, 60000)); // 60 s -- fire
        Require(ledger.Waited(7) == 60000);
        Require(ledger.Reached(7, 60000));
        Require(!ledger.Tick(7, 60000, 60000)); // 120 s -- must not fire again
        Require(!ledger.Tick(7, 60000, 60000));

        ledger.Clear(7);
        Require(!ledger.Tracking(7));
        Require(ledger.Waited(7) == 0);
        Require(ledger.Tick(7, 60000, 60000)); // new wait fires again
        Require(ledger.Waited(7) == 60000);
    }

    // Two players waiting independently each get their own one-shot notification.
    {
        WaitLedger ledger;
        Require(!ledger.Tick(1, 59000, 60000));
        Require(!ledger.Tick(2, 59000, 60000));
        Require(ledger.Tick(1, 1000, 60000));
        Require(!ledger.Reached(2, 60000));
        Require(ledger.Tick(2, 1000, 60000));
        Require(ledger.Size() == 2);
        ledger.ClearAll();
        Require(ledger.Size() == 0);
    }

    // DemandGate: one issue per (kind, key) inside the cooldown; other keys independent; a new
    // issue is allowed once the cooldown has elapsed.
    {
        DemandGate gate;
        Demand const lfg{1, 11, 25};
        Require(gate.TryIssue(lfg, 1000, 5000));
        Require(!gate.TryIssue(lfg, 2000, 5000));
        Require(!gate.TryIssue(lfg, 5999, 5000));
        Require(gate.TryIssue(lfg, 6000, 5000));

        Demand const bg{2, 11, 25};
        Require(gate.TryIssue(bg, 6001, 5000));
        Require(!gate.TryIssue(bg, 6002, 5000));

        gate.ForgetKind(1);
        Require(gate.TryIssue(lfg, 6003, 5000));
        gate.Clear();
        Require(gate.TryIssue(bg, 7000, 5000));
    }

    // PullCount: per-demand cap, remaining hard-cap headroom, and the already-at-cap boundary
    // (pool full of busy companions -- nothing new may be raised, the caller logs and waits).
    {
        Require(PullCount(25, 40, 25, 100) == 25);
        Require(PullCount(25, 40, 10, 100) == 10);
        Require(PullCount(25, 95, 25, 100) == 5);
        Require(PullCount(50, 100, 25, 100) == 0); // at the hard cap
        Require(PullCount(50, 120, 25, 100) == 0); // above the hard cap
        Require(PullCount(50, 40, 25, 0) == 25);   // hardCap 0 = uncapped
        Require(PullCount(0, 40, 25, 100) == 0);   // nothing demanded
        Require(PullCount(25, 40, 0, 100) == 0);   // per-demand raise disabled
        Require(PullCount(10, 98, 25, 100) == 2);
    }

    std::cout << "lazy_demand_tests: all checks passed\n";
    return 0;
}
