/*
 * Classes that must never appear in the companion pool.
 *
 * Stormbringer (class 16) is the current entry: its lightning visuals stay behind in the world after
 * the bot has moved on, and a realm full of them accumulates permanent effects. Excluding a class is
 * an operator decision, so the list is configuration (AiPlayerbot.ExcludedBotClasses and
 * CoaBots.ExcludedBotClasses, both comma separated); this header is the single place that parses it
 * so every spawn, roster and login path agrees on what "excluded" means.
 */

#ifndef MOD_COA_PLAYERBOTS_BOT_CLASS_POOL_H
#define MOD_COA_PLAYERBOTS_BOT_CLASS_POOL_H

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace BotClassPool
{
    // Splits a comma separated class list ("16", "16, 24", "") into class ids. Anything that is not a
    // number is ignored: a typo in the config must not silently disable the whole exclusion.
    inline std::unordered_set<std::uint8_t> ParseClassList(std::string const& raw)
    {
        std::unordered_set<std::uint8_t> classes;
        std::size_t start = 0;
        while (start <= raw.size())
        {
            std::size_t end = raw.find(',', start);
            if (end == std::string::npos)
                end = raw.size();

            // Trim whitespace and quotes so both `16` and `"16"` work: the same helper serves the
            // config file and a command line.
            auto const junk = [](char c)
            {
                return std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'';
            };

            std::string::size_type first = 0;
            while (first < end - start && junk(raw[start + first]))
                ++first;
            std::string::size_type last = end - start;
            while (last > first && junk(raw[start + last - 1]))
                --last;

            std::string const token = raw.substr(start + first, last - first);
            if (!token.empty())
            {
                try
                {
                    std::size_t used = 0;
                    unsigned long const value = std::stoul(token, &used);
                    // Anything that is not a number is a config typo and is dropped rather than
                    // compared against every character.
                    if (used == token.size() && value > 0 && value <= 255)
                        classes.insert(std::uint8_t(value));
                }
                catch (...)
                {
                }
            }

            if (end == raw.size())
                break;
            start = end + 1;
        }
        return classes;
    }

    inline std::unordered_set<std::uint8_t> Merge(std::string const& first, std::string const& second)
    {
        std::unordered_set<std::uint8_t> classes = ParseClassList(first);
        for (std::uint8_t classId : ParseClassList(second))
            classes.insert(classId);
        return classes;
    }

    inline bool Contains(std::unordered_set<std::uint8_t> const& classes, std::uint8_t classId)
    {
        return classes.count(classId) != 0;
    }

    // The predicate every write path asks: is this class allowed into the companion pool?
    inline bool AdmitsClass(std::unordered_set<std::uint8_t> const& excluded, std::uint8_t classId)
    {
        return !Contains(excluded, classId);
    }

    // Drops the excluded classes from a candidate list. Idempotent by construction: filtering an
    // already-filtered list returns the same list, which is what the roster rebuild relies on.
    inline std::vector<std::uint8_t> RemoveExcluded(std::vector<std::uint8_t> classes,
        std::unordered_set<std::uint8_t> const& excluded)
    {
        classes.erase(std::remove_if(classes.begin(), classes.end(),
            [&excluded](std::uint8_t classId) { return Contains(excluded, classId); }), classes.end());
        return classes;
    }

    // "16" or "16,24" from an unordered set, for a SQL IN (...) list. Empty when nothing is excluded.
    inline std::string ToSqlList(std::unordered_set<std::uint8_t> const& classes)
    {
        std::vector<std::uint8_t> sorted(classes.begin(), classes.end());
        std::sort(sorted.begin(), sorted.end());
        std::string list;
        for (std::uint8_t classId : sorted)
        {
            if (!list.empty())
                list += ",";
            list += std::to_string(unsigned(classId));
        }
        return list;
    }
}

#endif
