#include "BotPlayerTarget.h"

#include <cassert>
#include <cmath>
#include <limits>

using BotPlayerTarget::InReach;
using BotPlayerTarget::IsEngageOrder;
using BotPlayerTarget::Selection;
using BotPlayerTarget::StillFollowingSelection;

namespace
{
Selection Valid(float distance = 10.0f)
{
    Selection s;
    s.present = true;
    s.alive = true;
    s.inWorld = true;
    s.sameMap = true;
    s.attackable = true;
    s.hostileToLeader = true;
    s.playerControlled = false;
    s.targetToLeaderDistance = distance;
    return s;
}

void TestValidSelectionIsAnOrder()
{
    assert(IsEngageOrder(Valid(), 40.0f));
    assert(IsEngageOrder(Valid(40.0f), 40.0f));
}

void TestInvalidStatesAreRejected()
{
    { Selection s = Valid(); s.present = false; assert(!IsEngageOrder(s, 40.0f)); }
    { Selection s = Valid(); s.alive = false; assert(!IsEngageOrder(s, 40.0f)); }
    { Selection s = Valid(); s.inWorld = false; assert(!IsEngageOrder(s, 40.0f)); }
    { Selection s = Valid(); s.sameMap = false; assert(!IsEngageOrder(s, 40.0f)); }
    { Selection s = Valid(); s.attackable = false; assert(!IsEngageOrder(s, 40.0f)); }
}

void TestNonHostileSelectionsAreRejected()
{
    // A reputation-neutral quest giver (a Timbermaw, a city faction) is attackable for the
    // player's faction template, but clicking it to talk is not an engage order for the party.
    Selection s = Valid();
    s.hostileToLeader = false;
    assert(!IsEngageOrder(s, 40.0f));
}

void TestPlayerControlledTargetsAreRejected()
{
    // A PvP-flagged player or a player's pet must never be started by the selection path.
    Selection s = Valid(5.0f);
    s.playerControlled = true;
    assert(!IsEngageOrder(s, 40.0f));
}

void TestDistanceBoundary()
{
    assert(IsEngageOrder(Valid(39.9f), 40.0f));
    assert(IsEngageOrder(Valid(40.0f), 40.0f));
    assert(!IsEngageOrder(Valid(40.1f), 40.0f));
    assert(IsEngageOrder(Valid(0.0f), 40.0f));
    assert(!IsEngageOrder(Valid(-1.0f), 40.0f));
    assert(!IsEngageOrder(Valid(std::numeric_limits<float>::quiet_NaN()), 40.0f));
    assert(!IsEngageOrder(Valid(std::numeric_limits<float>::infinity()), 40.0f));
}

void TestBadMaxDistanceDisablesTheOrder()
{
    assert(!IsEngageOrder(Valid(1.0f), 0.0f));
    assert(!IsEngageOrder(Valid(1.0f), -5.0f));
    assert(!IsEngageOrder(Valid(1.0f), std::numeric_limits<float>::quiet_NaN()));
    assert(!IsEngageOrder(Valid(1.0f), std::numeric_limits<float>::infinity()));
}

void TestStillFollowingSelection()
{
    // Out of combat: only while the leader keeps the same unit selected.
    assert(StillFollowingSelection(true, false));
    assert(!StillFollowingSelection(false, false));
    // In combat: keep fighting until the fight ends, even if the leader deselects.
    assert(StillFollowingSelection(true, true));
    assert(StillFollowingSelection(false, true));
}
} // namespace

int main()
{
    TestValidSelectionIsAnOrder();
    TestInvalidStatesAreRejected();
    TestNonHostileSelectionsAreRejected();
    TestPlayerControlledTargetsAreRejected();
    TestDistanceBoundary();
    TestBadMaxDistanceDisablesTheOrder();
    TestStillFollowingSelection();
    return 0;
}
