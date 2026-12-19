// Unit tests for the Nexus survival policy (NexusSurvivalPolicy.h, header-only).
// Build (from the module directory):
//   cl /nologo /std:c++17 /EHsc /I src module\tests\nexus_survival_policy_tests.cpp
#include "NexusSurvivalPolicy.h"

#include <cmath>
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
}

int main()
{
    using namespace NexusSurvivalPolicy;
    constexpr float pi = 3.14159265358979323846f;

    // 1. No cold stacks: nothing to do.
    Check(DecideCold(0, false, false, false, 0) == ColdAction::None, "no stacks means no cold action");
    Check(DecideCold(0, true, true, true, 100) == ColdAction::None, "no stacks wins over rooted and casting");

    // 2. One stack and an emergency heal ending within 500 ms: finish the cast.
    Check(DecideCold(1, false, true, true, 500) == ColdAction::FinishHeal, "a heal finishing in 500 ms is finished");
    Check(DecideCold(1, false, true, true, 1) == ColdAction::FinishHeal, "a heal finishing in 1 ms is finished");
    Check(DecideCold(1, false, true, true, 501) == ColdAction::Move, "a heal with more than 500 ms left does not hold the bot");
    Check(DecideCold(1, false, true, true, 0) == ColdAction::Move, "a cast with no remaining time does not hold the bot");
    Check(DecideCold(1, false, true, false, 100) == ColdAction::Move, "a non-emergency cast is interrupted");

    // 3. Two or more stacks always move (or dispel when rooted), even during a heal.
    Check(DecideCold(2, false, true, true, 100) == ColdAction::Move, "two stacks break even a nearly finished heal");
    Check(DecideCold(3, false, false, false, 0) == ColdAction::Move, "three stacks move");

    // 4. Rooted with stacks: dispel the root.
    Check(DecideCold(1, true, false, false, 0) == ColdAction::DispelRoot, "rooted with cold asks for the root dispel");
    Check(DecideCold(2, true, true, false, 1000) == ColdAction::DispelRoot, "rooted takes priority over moving");

    // 5. Resurrection acceptance: out of combat always; in combat only an in-combat res.
    Check(CanAcceptResurrection(false, 0, false), "a dead combatant accepts an out-of-combat res after the fight");
    Check(!CanAcceptResurrection(true, 0, true), "a combat res without a spell id is refused");
    Check(!CanAcceptResurrection(true, 2006, false), "a combat res the spell cannot do mid-fight is refused");
    Check(CanAcceptResurrection(true, 2006, true), "a combat-capable res is accepted in combat");

    // 6. Readiness bypass never applies on Nexus.
    Check(CanBypassReadiness(false, true), "a timed-out non-Nexus bot may bypass readiness");
    Check(!CanBypassReadiness(false, false), "a non-Nexus bot that has not timed out may not bypass readiness");
    Check(!CanBypassReadiness(true, true), "a Nexus boss never bypasses readiness");

    // 7. Mana Surge area casts.
    Check(IsManaSurgeAreaCast(47696), "47696 is a Mana Surge area cast");
    Check(IsManaSurgeAreaCast(48054), "48054 is a Mana Surge area cast");
    Check(IsManaSurgeAreaCast(57046), "57046 is a Mana Surge area cast");
    Check(IsManaSurgeAreaCast(57047), "57047 is a Mana Surge area cast");
    Check(!IsManaSurgeAreaCast(48095), "the cold aura is not a Mana Surge area cast");
    Check(!IsManaSurgeAreaCast(0), "an empty spell id is not a Mana Surge area cast");

    // 8. Flank arc: 60 to 120 degrees off the boss facing.
    Check(!IsFlank(0.0f), "standing in front is not flanking");
    Check(IsFlank(pi / 3.0f), "60 degrees is flanking");
    Check(IsFlank(-pi / 2.0f), "directly to the side is flanking");
    Check(IsFlank(2.0f * pi / 3.0f), "120 degrees is flanking");
    Check(!IsFlank(pi), "directly behind is not flanking");
    Check(!IsFlank(pi / 4.0f), "45 degrees is not flanking");

    // 9. Holding outside the cast: only non-healers that finished escaping while a cast is still active.
    Check(MustHoldOutsideCast(true, true), "a non-healer holds after escaping an active area cast");
    Check(!MustHoldOutsideCast(true, true, true), "a healer does not hold after escaping");
    Check(!MustHoldOutsideCast(true, false), "no hold once the cast is gone");
    Check(!MustHoldOutsideCast(false, true), "no hold when the bot is not escaping");

    // 10. Area reach with a 2 yard safety margin.
    Check(!IsOutsideAreaCast(12.0f, 10.0f), "exactly at the margin is not outside");
    Check(IsOutsideAreaCast(12.01f, 10.0f), "beyond the margin is outside");
    Check(!IsOutsideAreaCast(10.0f, 10.0f), "inside the radius is not outside");

    // 11. Healing contact: stay within 35 yards or keep closing the gap.
    Check(KeepsHealingContact(40.0f, 35.0f), "moving inside 35 yards keeps contact");
    Check(KeepsHealingContact(45.0f, 40.0f), "closing the gap keeps contact");
    Check(!KeepsHealingContact(40.0f, 40.0f), "standing still beyond 35 yards loses contact");
    Check(!KeepsHealingContact(38.0f, 39.0f), "drifting away beyond 35 yards loses contact");

    // 12. Safe escape combines height, full path, length, line of sight and contact.
    Check(IsSafeEscape(1.5f, true, 20.0f, true, 20.0f, 15.0f), "a plain safe escape");
    Check(!IsSafeEscape(2.1f, true, 20.0f, true, 20.0f, 15.0f), "too much height change is unsafe");
    Check(!IsSafeEscape(-2.1f, true, 20.0f, true, 20.0f, 15.0f), "dropping too far is unsafe");
    Check(!IsSafeEscape(0.0f, false, 20.0f, true, 20.0f, 15.0f), "an incomplete path is unsafe");
    Check(!IsSafeEscape(0.0f, true, 35.1f, true, 20.0f, 15.0f), "a path over 35 yards is unsafe");
    Check(!IsSafeEscape(0.0f, true, 20.0f, false, 20.0f, 15.0f), "no healing line of sight is unsafe");
    Check(!IsSafeEscape(0.0f, true, 20.0f, true, 30.0f, 36.0f), "losing the healer is unsafe");

    std::printf(failures ? "\nFAILED (%d)\n" : "\nALL PASSED\n", failures);
    return failures ? 1 : 0;
}
