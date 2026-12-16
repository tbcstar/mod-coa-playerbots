#ifndef MOD_COA_PLAYERBOTS_BOT_FACTION_ALIGN_POLICY_H
#define MOD_COA_PLAYERBOTS_BOT_FACTION_ALIGN_POLICY_H

// Which side a companion is judged as when its group crosses the two factions, decided without a server: the facts are
// plain values so the rule can be exercised by module/tests/faction_align_tests.cpp.
//
// The rule itself is deliberately narrow. Alignment only ever applies to an ordinary party (never a battleground or
// battlefield raid, whose sides come from the instance), and only when the party's leader stands on the other side of
// the faction line from the bot. Everything else -- same side, no group, no leader, a leader that is the bot itself --
// keeps the bot's own race faction.
namespace BotFactionAlignPolicy
{
    struct AnchorFacts
    {
        bool hasGroup = false;
        bool isBattlegroundGroup = false;
        bool isBattlefieldGroup = false;
        bool hasLeader = false;
        bool leaderIsSelf = false;
        unsigned leaderTeam = 0; // TeamId: 0 Alliance, 1 Horde, 2 neutral
        unsigned botTeam = 0;
    };

    inline bool NeedsAlignment(AnchorFacts const& facts)
    {
        if (!facts.hasGroup || facts.isBattlegroundGroup || facts.isBattlefieldGroup)
            return false;
        if (!facts.hasLeader || facts.leaderIsSelf)
            return false;
        return facts.leaderTeam != facts.botTeam;
    }
}

#endif