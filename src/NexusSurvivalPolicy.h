#ifndef COA_BOTS_NEXUS_SURVIVAL_POLICY_H
#define COA_BOTS_NEXUS_SURVIVAL_POLICY_H

#include <cstdint>

namespace NexusSurvivalPolicy
{
enum class ColdAction
{
    None,
    FinishHeal,
    DispelRoot,
    Move
};

inline ColdAction DecideCold(std::uint32_t stacks, bool rooted, bool casting, bool emergencyHeal,
    std::uint32_t remainingMs)
{
    if (!stacks)
        return ColdAction::None;
    if (stacks == 1 && casting && emergencyHeal && remainingMs > 0 && remainingMs <= 500)
        return ColdAction::FinishHeal;
    if (rooted)
        return ColdAction::DispelRoot;
    return ColdAction::Move;
}

inline bool CanAcceptResurrection(bool activeCombat, std::uint32_t spellId, bool combatAllowed)
{
    return !activeCombat || (spellId != 0 && combatAllowed);
}

inline bool CanBypassReadiness(bool nexus, bool timedOut)
{
    return !nexus && timedOut;
}

inline bool IsManaSurgeAreaCast(std::uint32_t id)
{
    return id == 47696 || id == 48054 || id == 57046 || id == 57047;
}

inline bool IsFlank(float relative)
{
    constexpr float pi = 3.14159265358979323846f;
    float magnitude = relative < 0 ? -relative : relative;
    return magnitude >= pi / 3.0f && magnitude <= 2.0f * pi / 3.0f;
}

inline bool MustHoldOutsideCast(bool escaping, bool activeAreaCast, bool healer = false)
{
    return escaping && activeAreaCast && !healer;
}

inline bool IsOutsideAreaCast(float distance, float radius)
{
    return distance > radius + 2.0f;
}

inline bool KeepsHealingContact(float currentDistance, float nextDistance)
{
    return nextDistance <= 35.0f || nextDistance < currentDistance;
}

inline bool IsSafeEscape(float heightDelta, bool fullPath, float pathLength, bool healingLOS,
    float currentDistance, float nextDistance)
{
    return heightDelta >= -2.0f && heightDelta <= 2.0f && fullPath && pathLength <= 35.0f
        && healingLOS && KeepsHealingContact(currentDistance, nextDistance);
}
}

#endif
