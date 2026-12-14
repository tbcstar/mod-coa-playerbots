// Unit tests for BotRoleRoster::PlanAssignments and RowsOutsidePlan (header-only, no database).
// Build (from the module directory):
//   cl /nologo /EHsc /O2 /std:c++17 /I..\src role_roster_tests.cpp /Fe:role_roster_tests.exe
#include "BotRoleRosterPlan.h"

#include <cstdio>
#include <vector>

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

    BotRoleRoster::Candidate Make(uint32 guid, uint8 classId)
    {
        return BotRoleRoster::Candidate{guid, classId};
    }

    uint32 CountRole(BotRoleRoster::Plan const& plan, BotRoleRoster::Role role)
    {
        uint32 count = 0;
        for (BotRoleRoster::PlanRow const& row : plan.rows)
            if (row.role == role)
                ++count;
        return count;
    }
}

int main()
{
    // class 12 = tank/healer capable, class 20 = tank only, class 30 = dps only.
    auto capable = [](uint8 classId, BotRoleRoster::Role role)
    {
        switch (role)
        {
            case BotRoleRoster::Role::Tank: return classId == 12 || classId == 20;
            case BotRoleRoster::Role::Healer: return classId == 12;
            case BotRoleRoster::Role::Dps: return true;
        }
        return false;
    };

    // Exact 100/100/200 over a 400-companion roster.
    {
        std::vector<BotRoleRoster::Candidate> candidates;
        for (uint32 i = 0; i < 100; ++i)
            candidates.push_back(Make(1 + i, 20));  // 100 tank-only
        for (uint32 i = 0; i < 100; ++i)
            candidates.push_back(Make(101 + i, 12)); // 100 tank+healer capable
        for (uint32 i = 0; i < 200; ++i)
            candidates.push_back(Make(201 + i, 30)); // 200 dps
        BotRoleRoster::Plan const plan = BotRoleRoster::PlanAssignments(candidates, 100, 100, 200, capable);
        Check(plan.rows.size() == 400, "400 rows for 100/100/200");
        Check(CountRole(plan, BotRoleRoster::Role::Tank) == 100, "exactly 100 tanks");
        Check(CountRole(plan, BotRoleRoster::Role::Healer) == 100, "exactly 100 healers");
        Check(CountRole(plan, BotRoleRoster::Role::Dps) == 200, "exactly 200 dps");
        Check(plan.skipped == 0, "nothing skipped");
        Check(plan.notes.empty(), "no shortfall notes");
    }

    // Scarce roles are not stolen by the DPS fill: tank-only classes stay available for tanks.
    {
        std::vector<BotRoleRoster::Candidate> candidates;
        for (uint32 i = 0; i < 10; ++i)
            candidates.push_back(Make(1 + i, 20)); // tank-only
        for (uint32 i = 0; i < 5; ++i)
            candidates.push_back(Make(100 + i, 12)); // healer-capable (also tank)
        BotRoleRoster::Plan const plan = BotRoleRoster::PlanAssignments(candidates, 5, 5, 0, capable);
        Check(CountRole(plan, BotRoleRoster::Role::Tank) == 5, "5 tanks from tank-only pool");
        Check(CountRole(plan, BotRoleRoster::Role::Healer) == 5, "5 healers from healer-capable pool");
        Check(plan.rows.size() == 10, "10 assignments total");
    }

    // Shortfall is reported, never silently converted.
    {
        std::vector<BotRoleRoster::Candidate> candidates;
        for (uint32 i = 0; i < 10; ++i)
            candidates.push_back(Make(1 + i, 30)); // dps only
        BotRoleRoster::Plan const plan = BotRoleRoster::PlanAssignments(candidates, 5, 5, 0, capable);
        Check(CountRole(plan, BotRoleRoster::Role::Tank) == 0, "no fake tanks");
        Check(CountRole(plan, BotRoleRoster::Role::Healer) == 0, "no fake healers");
        Check(plan.notes.size() == 2, "two shortfall notes (tank+healer)");
    }

    // Determinism: shuffled input yields the same guid->role mapping.
    {
        std::vector<BotRoleRoster::Candidate> first;
        for (uint32 i = 1; i <= 30; ++i)
            first.push_back(Make(i, i % 2 ? 12 : 30));
        std::vector<BotRoleRoster::Candidate> second = first;
        std::reverse(second.begin(), second.end());
        BotRoleRoster::Plan const a = BotRoleRoster::PlanAssignments(first, 5, 5, 5, capable);
        BotRoleRoster::Plan const b = BotRoleRoster::PlanAssignments(second, 5, 5, 5, capable);
        Check(a.rows.size() == b.rows.size(), "same row count for shuffled input");
        bool same = true;
        for (size_t i = 0; i < a.rows.size() && i < b.rows.size(); ++i)
            same = same && a.rows[i].guid == b.rows[i].guid && a.rows[i].role == b.rows[i].role;
        Check(same, "guid order fixes the plan regardless of input order");
    }

    // Zero demand and empty roster are no-ops.
    {
        std::vector<BotRoleRoster::Candidate> candidates{Make(1, 12)};
        BotRoleRoster::Plan const plan = BotRoleRoster::PlanAssignments(candidates, 0, 0, 0, capable);
        Check(plan.rows.empty(), "zero demand assigns nothing");
        Check(plan.skipped == 1, "candidate counted as skipped");
        BotRoleRoster::Plan const empty = BotRoleRoster::PlanAssignments({}, 1, 1, 1, capable);
        Check(empty.rows.empty() && empty.notes.size() == 3, "empty roster reports three shortfalls");
    }

    // Reconciliation, the 253 case: a table a 100/100/200 run filled (400 rows) plus nine rows a
    // manual switch left behind holds 409; a 100/100/150 plan names 350, so exactly 59 rows are
    // outside it. Overwriting the plan without deleting them is what left the table at 409.
    {
        std::vector<BotRoleRoster::Candidate> candidates;
        for (uint32 i = 0; i < 100; ++i)
            candidates.push_back(Make(1 + i, 20));
        for (uint32 i = 0; i < 100; ++i)
            candidates.push_back(Make(101 + i, 12));
        for (uint32 i = 0; i < 200; ++i)
            candidates.push_back(Make(201 + i, 30));

        BotRoleRoster::Plan const oldPlan = BotRoleRoster::PlanAssignments(candidates, 100, 100, 200, capable);
        std::vector<uint32> existing;
        for (BotRoleRoster::PlanRow const& row : oldPlan.rows)
            existing.push_back(row.guid);
        for (uint32 guid = 9001; guid < 9010; ++guid)
            existing.push_back(guid);
        Check(existing.size() == 409, "table holds 409 rows before the smaller rebalance");

        BotRoleRoster::Plan const plan = BotRoleRoster::PlanAssignments(candidates, 100, 100, 150, capable);
        Check(plan.rows.size() == 350, "350 planned rows for 100/100/150");
        std::vector<uint32> const outside = BotRoleRoster::RowsOutsidePlan(existing, plan);
        Check(outside.size() == 59, "exactly 59 rows outside the plan are removed");

        std::vector<uint32> reconciled;
        for (BotRoleRoster::PlanRow const& row : plan.rows)
            reconciled.push_back(row.guid);
        Check(reconciled.size() == 350, "table converges to the declared 350");
        Check(BotRoleRoster::RowsOutsidePlan(reconciled, plan).empty(), "a second real run removes nothing");
    }

    // An excluded class keeps no rows: its guids are not candidates, so the plan cannot name them.
    {
        std::vector<BotRoleRoster::Candidate> candidates;
        for (uint32 i = 0; i < 40; ++i)
            candidates.push_back(Make(1 + i, 20));
        std::vector<uint32> existing;
        for (uint32 guid = 1; guid <= 50; ++guid)
            existing.push_back(guid); // guids 41..50 are the excluded class left over from an older build
        BotRoleRoster::Plan const plan = BotRoleRoster::PlanAssignments(candidates, 20, 0, 20, capable);
        std::vector<uint32> const outside = BotRoleRoster::RowsOutsidePlan(existing, plan);
        bool excludedGone = true;
        for (uint32 guid = 41; guid <= 50; ++guid)
            excludedGone = excludedGone && std::find(outside.begin(), outside.end(), guid) != outside.end();
        Check(excludedGone, "rows of an excluded class are outside the plan");
        Check(plan.rows.size() == 40 && outside.size() == 10, "reconciled table keeps only the 40 candidates");
    }

    std::printf(failures == 0 ? "role_roster_tests: all checks passed\n" : "role_roster_tests: %d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
