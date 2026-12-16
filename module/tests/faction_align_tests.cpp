#include "BotFactionAlignPolicy.h"
#include <cassert>
#include <iostream>

// Cross-faction companions: the anchor rule decides whether a bot is judged as the leader's side. Every case below is a
// boundary the reaction hook depends on, kept here because the hook itself needs a live server to exercise.
int main()
{
    using namespace BotFactionAlignPolicy;

    AnchorFacts noGroup;
    assert(!NeedsAlignment(noGroup));

    AnchorFacts sameSide;
    sameSide.hasGroup = true;
    sameSide.hasLeader = true;
    sameSide.leaderTeam = 0;
    sameSide.botTeam = 0;
    assert(!NeedsAlignment(sameSide));

    AnchorFacts crossSide;
    crossSide.hasGroup = true;
    crossSide.hasLeader = true;
    crossSide.leaderTeam = 0; // Alliance leader
    crossSide.botTeam = 1;    // Horde-raced companion
    assert(NeedsAlignment(crossSide));

    AnchorFacts neutralBot;
    neutralBot.hasGroup = true;
    neutralBot.hasLeader = true;
    neutralBot.leaderTeam = 1; // neutral companions follow a Horde leader too
    neutralBot.botTeam = 2;
    assert(NeedsAlignment(neutralBot));

    AnchorFacts neutralLeader;
    neutralLeader.hasGroup = true;
    neutralLeader.hasLeader = true;
    neutralLeader.leaderTeam = 2; // a side-less leader still anchors: its companions are judged neutral
    neutralLeader.botTeam = 0;
    assert(NeedsAlignment(neutralLeader));

    AnchorFacts leaderIsSelf;
    leaderIsSelf.hasGroup = true;
    leaderIsSelf.hasLeader = true;
    leaderIsSelf.leaderIsSelf = true;
    leaderIsSelf.leaderTeam = 1;
    leaderIsSelf.botTeam = 0;
    assert(!NeedsAlignment(leaderIsSelf));

    AnchorFacts noLeader;
    noLeader.hasGroup = true;
    noLeader.leaderTeam = 0;
    noLeader.botTeam = 1;
    assert(!NeedsAlignment(noLeader));

    AnchorFacts battleground;
    battleground.hasGroup = true;
    battleground.hasLeader = true;
    battleground.isBattlegroundGroup = true;
    battleground.leaderTeam = 0;
    battleground.botTeam = 1;
    assert(!NeedsAlignment(battleground));

    AnchorFacts battlefield;
    battlefield.hasGroup = true;
    battlefield.hasLeader = true;
    battlefield.isBattlefieldGroup = true;
    battlefield.leaderTeam = 0;
    battlefield.botTeam = 1;
    assert(!NeedsAlignment(battlefield));

    std::cout << "Faction align policy: all 9 anchor invariants (no group, same side, cross side, neutral bot, "
                 "neutral leader, self leader, missing leader, battleground, battlefield) passed.\n";
    return 0;
}