// Standalone checks for BotPartyEngage (the pure half of party auto-engage). No world needed:
//   cl /nologo /EHsc /std:c++17 /I src tools/party-engage/test_party_engage.cpp /Fe:test.exe
// or
//   g++ -std=c++17 -I src tools/party-engage/test_party_engage.cpp -o test_party_engage
// Exits 0 when every check passes.

#include "BotPartyEngage.h"

#include <cstdio>
#include <initializer_list>

using namespace BotPartyEngage;

static int failures = 0;
static int checks = 0;

#define CHECK(expr)                                                              \
    do {                                                                         \
        ++checks;                                                                \
        if (!(expr)) {                                                           \
            ++failures;                                                          \
            std::printf("FAIL line %d: %s\n", __LINE__, #expr);                  \
        }                                                                        \
    } while (0)

static BotMember Bot(Role role, bool resting = false, bool alive = true, bool sameMap = true)
{
    BotMember m;
    m.isBot = true;
    m.role = role;
    m.resting = resting;
    m.alive = alive;
    m.sameMap = sameMap;
    return m;
}

static PartyMember Fit(bool isBot = true, bool usesMana = false, float manaPct = 100.0f, float healthPct = 100.0f)
{
    PartyMember m;
    m.isBot = isBot;
    m.usesMana = usesMana;
    m.manaPct = manaPct;
    m.healthPct = healthPct;
    return m;
}

int main()
{
    // ---- PickInitiator -------------------------------------------------------------------
    // Tank first, even when a damage bot comes earlier in group order.
    {
        std::vector<BotMember> party = { Bot(Role::DamageOrSupport), Bot(Role::Tank), Bot(Role::Healer) };
        CHECK(PickInitiator(party) == 1);
    }
    // No tank: the first damage/support bot initiates, the rest follow it.
    {
        std::vector<BotMember> party = { Bot(Role::Healer), Bot(Role::DamageOrSupport), Bot(Role::DamageOrSupport) };
        CHECK(PickInitiator(party) == 1);
    }
    // Healers never start a fight.
    {
        std::vector<BotMember> party = { Bot(Role::Healer), Bot(Role::Healer) };
        CHECK(PickInitiator(party) == -1);
    }
    // A resting tank is skipped; another tank (or the damage bot) leads instead only if fit.
    {
        std::vector<BotMember> party = { Bot(Role::Tank, true), Bot(Role::Tank), Bot(Role::DamageOrSupport) };
        CHECK(PickInitiator(party) == 1);
    }
    {
        std::vector<BotMember> party = { Bot(Role::Tank, true), Bot(Role::DamageOrSupport), Bot(Role::Healer) };
        CHECK(PickInitiator(party) == 1);
    }
    // Dead, off-map and real-player entries are skipped.
    {
        std::vector<BotMember> party;
        BotMember player; player.isBot = false; player.role = Role::Tank;
        party.push_back(player);
        party.push_back(Bot(Role::Tank, false, false));
        BotMember offMap = Bot(Role::Tank); offMap.sameMap = false; party.push_back(offMap);
        party.push_back(Bot(Role::DamageOrSupport, true));
        CHECK(PickInitiator(party) == -1);
    }
    // Empty party.
    {
        std::vector<BotMember> party;
        CHECK(PickInitiator(party) == -1);
    }

    // ---- EvaluateParty / FirstBlocker ----------------------------------------------------
    // A fit party, including a caster at full mana and a non-caster with no mana, is not held.
    {
        std::vector<PartyMember> party = { Fit(), Fit() };
        PartyMember warrior = Fit(true, false, 0.0f);
        party.push_back(warrior);
        PartyMember caster = Fit(true, true, 60.0f);
        party.push_back(caster);
        CHECK(FirstBlocker(party) == WaitReason::None);
    }
    // A dead member on the same map holds the party; a dead member elsewhere is ignored.
    {
        PartyMember dead = Fit(); dead.alive = false;
        CHECK(EvaluateParty(dead) == WaitReason::MemberDead);
        std::vector<PartyMember> party = { Fit(), dead };
        CHECK(FirstBlocker(party) == WaitReason::MemberDead);
        dead.sameMap = false;
        CHECK(EvaluateParty(dead) == WaitReason::None);
    }
    // Any member already fighting holds a new pull (do not start a second fight).
    {
        PartyMember fighting = Fit(); fighting.inCombat = true;
        CHECK(EvaluateParty(fighting) == WaitReason::MemberInCombat);
        std::vector<PartyMember> party = { Fit(), fighting, Fit() };
        CHECK(FirstBlocker(party) == WaitReason::MemberInCombat);
    }
    // Too far behind: > 35 yd holds, exactly 35 yd is fine.
    {
        PartyMember far = Fit(); far.distanceFromInitiator = 35.1f;
        CHECK(EvaluateParty(far) == WaitReason::MemberTooFar);
        PartyMember edge = Fit(); edge.distanceFromInitiator = 35.0f;
        CHECK(EvaluateParty(edge) == WaitReason::None);
    }
    // Hurt: < 70% holds, exactly 70% is fine.
    {
        PartyMember hurt = Fit(true, false, 0.0f, 69.9f);
        CHECK(EvaluateParty(hurt) == WaitReason::MemberHurt);
        PartyMember edge = Fit(true, false, 0.0f, 70.0f);
        CHECK(EvaluateParty(edge) == WaitReason::None);
    }
    // Low mana only matters for members that use mana: < 60% holds, 60% is fine.
    {
        PartyMember low = Fit(true, true, 59.9f);
        CHECK(EvaluateParty(low) == WaitReason::MemberLowMana);
        PartyMember edge = Fit(true, true, 60.0f);
        CHECK(EvaluateParty(edge) == WaitReason::None);
        PartyMember rage = Fit(true, false, 0.0f);
        CHECK(EvaluateParty(rage) == WaitReason::None);
    }
    // A resting/fleeing/recovering bot holds the party; a real player's resting flag is ignored.
    {
        PartyMember restingBot = Fit(); restingBot.resting = true;
        CHECK(EvaluateParty(restingBot) == WaitReason::MemberResting);
        PartyMember restingPlayer = Fit(false); restingPlayer.resting = true;
        CHECK(EvaluateParty(restingPlayer) == WaitReason::None);
    }
    // Members on another map never hold this map's pull (combat/hurt/low mana there is not ours).
    {
        PartyMember elsewhere = Fit(true, true, 10.0f, 10.0f);
        elsewhere.sameMap = false;
        elsewhere.inCombat = true;
        CHECK(EvaluateParty(elsewhere) == WaitReason::None);
    }
    // First blocker in group order decides the reason.
    {
        PartyMember low = Fit(true, true, 10.0f);
        PartyMember hurt = Fit(true, false, 0.0f, 10.0f);
        std::vector<PartyMember> party = { Fit(), low, hurt };
        CHECK(FirstBlocker(party) == WaitReason::MemberLowMana);
    }

    // ---- PickTarget ----------------------------------------------------------------------
    // The player's selected hostile wins over anything closer.
    {
        std::vector<TargetCandidate> targets = {
            { true, false, 3.0f },
            { true, true, 38.0f },
            { true, false, 5.0f },
        };
        CHECK(PickTarget(targets) == 1);
    }
    // A disallowed player selection is ignored: the nearest allowed hostile is used.
    {
        std::vector<TargetCandidate> targets = {
            { false, true, 1.0f },
            { true, false, 12.0f },
            { true, false, 4.0f },
        };
        CHECK(PickTarget(targets) == 2);
    }
    // Nothing allowed (or only disallowed candidates) means no fight starts.
    {
        std::vector<TargetCandidate> targets = {
            { false, true, 2.0f },
            { false, false, 3.0f },
        };
        CHECK(PickTarget(targets) == -1);
        std::vector<TargetCandidate> empty;
        CHECK(PickTarget(empty) == -1);
    }
    // With no player selection, the nearest allowed target is used.
    {
        std::vector<TargetCandidate> targets = {
            { true, false, 20.0f },
            { true, false, 6.5f },
            { true, false, 9.0f },
        };
        CHECK(PickTarget(targets) == 1);
    }

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
