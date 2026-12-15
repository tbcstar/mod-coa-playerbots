/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3
 * license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#ifndef COA_PLAYERBOTS_BOT_PARTY_ENGAGE_H
#define COA_PLAYERBOTS_BOT_PARTY_ENGAGE_H

#include <cstddef>
#include <cstdint>
#include <vector>

// Party auto-engage for a player-led party in the open world (CoaBots.Party.AutoEngage).
// Player report: "bots in the party never start a fight, they only hit what the player has
// selected". The decisions live here, pure, so they can be tested without a world; BotAI.cpp
// does the target scan and the actual attack:
//   * PickInitiator -- exactly one bot starts the fight: the first fit tank in group order,
//     otherwise the first fit damage/support bot. Healers never start one, and a resting,
//     dead, fleeing or off-map bot is skipped. Everyone else keeps following focus fire.
//   * EvaluateParty / FirstBlocker -- the party holds the pull while a member is dead (same
//     map), in combat, more than LeashRadius from the initiator, below MinHealthPct health or
//     (when the member uses mana) below MinManaPct mana, or a bot is resting/recovering.
//   * PickTarget -- the player's own selection wins over any candidate; otherwise the nearest
//     allowed hostile is used. A target is only a candidate if BotAI's filter allowed it.
namespace BotPartyEngage
{
    constexpr float LeashRadius = 35.0f;
    constexpr float MinHealthPct = 70.0f;
    constexpr float MinManaPct = 60.0f;
    constexpr float DefaultRadius = 25.0f;
    constexpr float PlayerPickMinRadius = 40.0f;
    constexpr std::uint32_t DefaultCooldownMs = 3000;

    enum class Role
    {
        Tank,
        DamageOrSupport,
        Healer,
    };

    struct BotMember
    {
        bool isBot = false;
        bool alive = true;
        bool sameMap = true;
        bool resting = false; // isResting || fleeing || recovering after death
        Role role = Role::DamageOrSupport;
    };

    // Index into `members` of the one bot that should start the next fight, or -1 when no bot
    // can (no tank and no damage/support bot is fit to lead).
    inline int PickInitiator(std::vector<BotMember> const& members)
    {
        for (int pass = 0; pass < 2; ++pass)
        {
            for (std::size_t i = 0; i < members.size(); ++i)
            {
                BotMember const& m = members[i];
                if (!m.isBot || !m.alive || !m.sameMap || m.resting)
                    continue;
                if (pass == 0 ? m.role != Role::Tank : m.role != Role::DamageOrSupport)
                    continue;
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    struct PartyMember
    {
        bool isBot = false;
        bool alive = true;
        bool sameMap = true;
        bool inCombat = false;
        bool resting = false;
        float distanceFromInitiator = 0.0f;
        float healthPct = 100.0f;
        bool usesMana = false;
        float manaPct = 100.0f;
    };

    enum class WaitReason
    {
        None,
        MemberDead,
        MemberInCombat,
        MemberTooFar,
        MemberHurt,
        MemberLowMana,
        MemberResting,
    };

    // The reason this member alone makes the party wait, or None when the member is fit.
    inline WaitReason EvaluateParty(PartyMember const& m)
    {
        if (!m.alive)
            return m.sameMap ? WaitReason::MemberDead : WaitReason::None;
        if (!m.sameMap)
            return WaitReason::None;
        if (m.inCombat)
            return WaitReason::MemberInCombat;
        if (m.distanceFromInitiator > LeashRadius)
            return WaitReason::MemberTooFar;
        if (m.healthPct < MinHealthPct)
            return WaitReason::MemberHurt;
        if (m.usesMana && m.manaPct < MinManaPct)
            return WaitReason::MemberLowMana;
        if (m.isBot && m.resting)
            return WaitReason::MemberResting;
        return WaitReason::None;
    }

    // First blocker in group order, or None when the whole party is fit to fight.
    inline WaitReason FirstBlocker(std::vector<PartyMember> const& members)
    {
        for (PartyMember const& m : members)
            if (WaitReason const r = EvaluateParty(m); r != WaitReason::None)
                return r;
        return WaitReason::None;
    }

    struct TargetCandidate
    {
        bool allowed = false;
        bool playerSelected = false;
        float distance = 0.0f;
    };

    // Index of the target to engage, or -1 when there is none: an allowed target the player has
    // selected wins; otherwise the nearest allowed target.
    inline int PickTarget(std::vector<TargetCandidate> const& candidates)
    {
        for (std::size_t i = 0; i < candidates.size(); ++i)
            if (candidates[i].allowed && candidates[i].playerSelected)
                return static_cast<int>(i);

        int best = -1;
        float bestDistance = 0.0f;
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            TargetCandidate const& c = candidates[i];
            if (!c.allowed)
                continue;
            if (best < 0 || c.distance < bestDistance)
            {
                best = static_cast<int>(i);
                bestDistance = c.distance;
            }
        }
        return best;
    }
}

#endif
