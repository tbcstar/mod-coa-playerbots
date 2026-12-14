// Unit tests for the companion class-pool exclusion (BotClassPool.h, header only, no worldserver).
// Build (from the module directory, on any machine with a C++17 compiler):
//   g++ -std=c++17 -I src tests/bot_class_pool_tests.cpp -o /tmp/bot_class_pool_tests
#include "BotClassPool.h"

#include <cstdio>
#include <string>
#include <vector>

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

    using BotClassPool::AdmitsClass;
    using BotClassPool::Contains;
    using BotClassPool::Merge;
    using BotClassPool::ParseClassList;
    using BotClassPool::RemoveExcluded;
    using BotClassPool::ToSqlList;

    void ParsesOneClass()
    {
        auto const classes = ParseClassList("16");
        Check(classes.size() == 1 && Contains(classes, 16), "\"16\" parses to class 16");
    }

    void ParsesListsWithWhitespaceAndQuotes()
    {
        auto const classes = ParseClassList(" 16 , 24 ,\t16 ");
        Check(classes.size() == 2 && Contains(classes, 16) && Contains(classes, 24),
            "whitespace, duplicates and a trailing comma still give {16,24}");

        auto const quoted = ParseClassList("\"16\"");
        Check(quoted.size() == 1 && Contains(quoted, 16), "quoted \"16\" parses to class 16");
    }

    // A typo must not silently disable the whole exclusion, and 0/256 are not valid class ids.
    void DropsGarbage()
    {
        Check(ParseClassList("").empty(), "an empty config excludes nothing");
        Check(ParseClassList("abc").empty(), "a non-numeric token is dropped");
        Check(ParseClassList("0").empty(), "class 0 is not a class");
        Check(ParseClassList("256").empty(), "class 256 does not fit in a uint8");
        Check(ParseClassList("16x").empty(), "a trailing character invalidates the token");

        auto const mixed = ParseClassList("16,oops,24");
        Check(mixed.size() == 2 && Contains(mixed, 16) && Contains(mixed, 24),
            "a bad token in the middle keeps the good ones");
    }

    void MergesBothConfigKeys()
    {
        auto const merged = Merge("16", "24, 16");
        Check(merged.size() == 2 && Contains(merged, 16) && Contains(merged, 24),
            "AiPlayerbot.ExcludedBotClasses and CoaBots.ExcludedBotClasses are merged");

        auto const empty = Merge("", "");
        Check(empty.empty(), "two empty keys exclude nothing");
    }

    void AdmitsEverythingElse()
    {
        auto const excluded = Merge("", "16");
        Check(!AdmitsClass(excluded, 16), "stormbringer is not admitted");
        Check(AdmitsClass(excluded, 12), "barbarian is still admitted");
        Check(AdmitsClass(Merge("", ""), 16), "with no config every class is admitted");
    }

    // The roster rebuild asks this: a stormbringer candidate must not survive into a plan row.
    void RosterKeepsStormbringerOut()
    {
        auto const excluded = Merge("", "16");
        std::vector<std::uint8_t> const candidates{12, 16, 24, 16, 32};
        std::vector<std::uint8_t> const kept = RemoveExcluded(candidates, excluded);
        Check(kept.size() == 3, "filtering the candidate list drops both stormbringers");
        for (std::uint8_t classId : kept)
            Check(classId != 16, "no surviving candidate is class 16");
        Check(kept == std::vector<std::uint8_t>({12, 24, 32}), "the surviving order is unchanged");
    }

    // The cleanup runs twice in a row in the acceptance checklist; the second run must change nothing.
    void CleanupIsIdempotent()
    {
        auto const excluded = Merge("", "16");
        std::vector<std::uint8_t> const candidates{16, 12, 16};
        std::vector<std::uint8_t> const once = RemoveExcluded(candidates, excluded);
        std::vector<std::uint8_t> const twice = RemoveExcluded(once, excluded);
        Check(once == twice, "a second cleanup pass returns the same list");
        Check(once == std::vector<std::uint8_t>({12}), "only the admitted class survives");
    }

    void SqlListMatchesOnlyTheExcludedClass()
    {
        Check(ToSqlList(Merge("", "16")) == "16", "the SQL IN list is exactly 16");
        Check(ToSqlList(Merge("24", "16")) == "16,24", "the SQL IN list is sorted");
        Check(ToSqlList(Merge("", "")).empty(), "an empty exclusion produces no SQL filter at all");
    }
}

int main()
{
    ParsesOneClass();
    ParsesListsWithWhitespaceAndQuotes();
    DropsGarbage();
    MergesBothConfigKeys();
    AdmitsEverythingElse();
    RosterKeepsStormbringerOut();
    CleanupIsIdempotent();
    SqlListMatchesOnlyTheExcludedClass();

    if (failures == 0)
    {
        std::printf("all bot class pool tests passed\n");
        return 0;
    }
    std::printf("%d bot class pool test(s) failed\n", failures);
    return 1;
}
