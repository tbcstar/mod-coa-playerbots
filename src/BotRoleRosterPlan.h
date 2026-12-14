#ifndef COA_BOT_ROLE_ROSTER_PLAN_H
#define COA_BOT_ROLE_ROSTER_PLAN_H

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Same fixed-width typedefs as src/common/Define.h (identical redeclaration is legal), so this
// header stays standalone for the unit test.
typedef std::uint32_t uint32;
typedef std::uint8_t uint8;

// Pure role-assignment planning, kept header-only so the unit test can exercise it without the
// database layer. BotRoleRoster owns persistence on top of these types.
namespace BotRoleRoster
{
enum class Role : uint8
{
    Tank = 0,
    Healer = 1,
    Dps = 2,
};

inline char const* RoleName(Role role)
{
    switch (role)
    {
        case Role::Tank: return "tank";
        case Role::Healer: return "healer";
        case Role::Dps: return "dps";
    }
    return "dps";
}

inline bool ParseRole(std::string const& text, Role& out)
{
    std::string lowered = text;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (lowered == "tank")
    {
        out = Role::Tank;
        return true;
    }
    if (lowered == "healer" || lowered == "heal")
    {
        out = Role::Healer;
        return true;
    }
    if (lowered == "dps" || lowered == "damage")
    {
        out = Role::Dps;
        return true;
    }
    return false;
}

struct Candidate
{
    uint32 guid = 0;
    uint8 classId = 0;
};

struct PlanRow
{
    uint32 guid = 0;
    Role role = Role::Dps;
    uint32 spec = 0;
};

struct Plan
{
    std::vector<PlanRow> rows;
    uint32 tanks = 0;
    uint32 healers = 0;
    uint32 dps = 0;
    uint32 skipped = 0;
    std::vector<std::string> notes;
};

using CapabilityFn = std::function<bool(uint8 classId, Role role)>;

// Deterministic assignment: tanks first, then healers, then DPS, each from the candidates whose
// class can actually fill the role (scarce roles are never spent on DPS slots). Candidates are
// processed in guid order so two runs over the same roster produce the same plan. A shortfall is
// reported in notes instead of silently degrading another role.
inline Plan PlanAssignments(std::vector<Candidate> const& candidates, uint32 wantTanks, uint32 wantHealers,
    uint32 wantDps, CapabilityFn const& capable)
{
    Plan plan;

    std::vector<Candidate> sorted = candidates;
    std::sort(sorted.begin(), sorted.end(), [](Candidate const& a, Candidate const& b) { return a.guid < b.guid; });

    std::vector<bool> used(sorted.size(), false);
    auto place = [&](Role role, uint32 want) -> uint32
    {
        uint32 placed = 0;
        for (size_t i = 0; i < sorted.size() && placed < want; ++i)
        {
            if (used[i] || !capable(sorted[i].classId, role))
                continue;
            used[i] = true;
            plan.rows.push_back(PlanRow{sorted[i].guid, role, 0});
            ++placed;
        }
        return placed;
    };

    plan.tanks = place(Role::Tank, wantTanks);
    plan.healers = place(Role::Healer, wantHealers);
    plan.dps = place(Role::Dps, wantDps);

    if (plan.tanks < wantTanks)
        plan.notes.push_back("tank shortfall: wanted " + std::to_string(wantTanks) + ", placed " + std::to_string(plan.tanks));
    if (plan.healers < wantHealers)
        plan.notes.push_back("healer shortfall: wanted " + std::to_string(wantHealers) + ", placed " + std::to_string(plan.healers));
    if (plan.dps < wantDps)
        plan.notes.push_back("dps shortfall: wanted " + std::to_string(wantDps) + ", placed " + std::to_string(plan.dps));

    for (size_t i = 0; i < sorted.size(); ++i)
        if (!used[i])
            ++plan.skipped;

    return plan;
}

// Rows the plan does not name, i.e. the rows a rebalance has to delete for the table to end up
// holding exactly the planned roster. Writing the plan alone never converges: a smaller run leaves
// the previous run's extra guids in place, and a class that is now excluded keeps the rows an older
// build wrote for it, so the table only ever grows.
inline std::vector<uint32> RowsOutsidePlan(std::vector<uint32> const& existingGuids, Plan const& plan)
{
    std::vector<uint32> planned;
    planned.reserve(plan.rows.size());
    for (PlanRow const& row : plan.rows)
        planned.push_back(row.guid);
    std::sort(planned.begin(), planned.end());

    std::vector<uint32> outside;
    outside.reserve(existingGuids.size());
    for (uint32 guid : existingGuids)
        if (!std::binary_search(planned.begin(), planned.end(), guid))
            outside.push_back(guid);
    std::sort(outside.begin(), outside.end());
    return outside;
}
}

#endif
