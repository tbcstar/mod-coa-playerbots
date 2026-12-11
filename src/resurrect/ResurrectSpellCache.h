/*
 * BotResurrect::SpellCache ??per-bot memo for the resurrection spell lookup used by
 * BotMgr::UpdateCompanionResurrects.
 *
 * The bot's spell map is walked on every retry otherwise. The walk is only re-run when the
 * bot's spellbook revision changes (LearnSpell/RemoveSpell bump it), so learns and unlearns
 * still swap the spell immediately. A cached "no resurrection spell" (0) is kept and only
 * re-resolved after a revision change. Revision 0 is a valid initial state, so misses are
 * detected by entry presence rather than by a sentinel revision.
 */

#ifndef MOD_COA_PLAYERBOTS_RESURRECT_SPELL_CACHE_H
#define MOD_COA_PLAYERBOTS_RESURRECT_SPELL_CACHE_H

#include <cstdint>
#include <unordered_map>

namespace BotResurrect
{
    struct SpellCache
    {
        struct Entry
        {
            uint32_t revision = 0;
            uint32_t spellId = 0;
        };

        std::unordered_map<uint64_t, Entry> entries;

        template <class FindFn>
        uint32_t Resolve(uint64_t botKey, uint32_t revision, FindFn&& find)
        {
            auto it = entries.find(botKey);
            if (it != entries.end() && it->second.revision == revision)
                return it->second.spellId;

            uint32_t const spellId = find();
            entries[botKey] = Entry{revision, spellId};
            return spellId;
        }

        void Erase(uint64_t botKey) { entries.erase(botKey); }
        void Clear() { entries.clear(); }
    };
}

#endif

