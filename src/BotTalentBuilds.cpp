/*
 * mod-coa-playerbots
 *
 * In-memory talent build storage and allocation for custom Ascension classes.
 * Sourced from reference/ascensionsidekick-level-builds.json.
 */

#include "engine/BotDebugLog.h"
#include "BotTalentBuilds.h"
#include "AscensionClassServiceBridge.h"
#include "AscensionCoATalentData.h"
#include "BotAI.h"
#include "composition/RoleComposition.h"
#include "BotMgr.h"
#include "AscensionFreepick.h"
#include "profiles/ProfileRegistry.h"
#include "AscensionSpellProgressionData.h"
#include <tuple>
#include "BotRebornSpecChoice.h"
#include "ClassSpecRoles.h"
#include "BotRoleRoster.h"
#include "engine/BotRuleset.h"
#include "Config.h"
#include "Log.h"
#include "Player.h"
#include "SpellMgr.h"
#include <algorithm>
#include <cctype>
#include <atomic>
#include <boost/bind/placeholders.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace BotTalentBuilds
{
namespace
{
std::unordered_map<uint32, TalentBuild> s_builds;
std::mutex s_buildsMutex;
bool s_initialized = false;

std::atomic<uint32> s_lookups{0};
std::atomic<uint32> s_hits{0};
std::unordered_set<uint32> s_missLogged;
std::mutex s_missMutex;

// Warcraft Reborn talent builds: one 51-point plan per class and spec (see RebornTalentBuilds.inc).
struct RebornPick
{
    uint32 spell;
    uint32 level;
};

struct RebornBuild
{
    uint8 classId;
    uint8 spec;
    uint16 first;
    uint16 count;
};

#include "RebornTalentBuilds.inc"

RebornBuild const* FindRebornBuild(uint8 classId, uint32 spec)
{
    for (RebornBuild const& build : REBORN_BUILDS)
        if (build.classId == classId && build.spec == spec)
            return &build;
    return nullptr;
}

uint32 MakeBuildKey(uint8 classId, uint32 specId)
{
    return (uint32(classId) << 16) | (specId & 0xFFFF);
}

AscensionCompatData::CoATalentEntry const* FindTalentEntry(uint32 entryId)
{
    auto itr = std::lower_bound(
        AscensionCompatData::CoATalentEntries.begin(),
        AscensionCompatData::CoATalentEntries.end(), entryId,
        [](AscensionCompatData::CoATalentEntry const& entry, uint32 id) {
            return entry.EntryId < id;
        });

    if (itr != AscensionCompatData::CoATalentEntries.end() && itr->EntryId == entryId)
        return &*itr;
    return nullptr;
}

uint32 ResolveTalentSpellId(uint32 entryId, uint8 rank)
{
    if (rank == 0)
        return 0;

    if (AscensionCompatData::CoATalentEntry const* entry = FindTalentEntry(entryId))
    {
        if (rank <= entry->SpellCount && rank <= 3)
            return entry->SpellIds[rank - 1];
    }
    return 0;
}

std::string FindBuildsJsonPath()
{
    std::string configPath = sConfigMgr->GetOption<std::string>("CoaBots.TalentBuildsPath", "");
    if (!configPath.empty() && std::filesystem::exists(configPath))
        return configPath;

    // The wowstar pipeline output comes first: it is the maintained reference with page
    // provenance (source URL, site version, fetch date). The ascensionsidekick file stays as
    // the fallback so older installs keep working without touching their config.
    std::vector<std::string> candidates = {
        "reference/wowstar-talent-builds.json",
        "../reference/wowstar-talent-builds.json",
        "../../reference/wowstar-talent-builds.json",
        "../mod-coa-playerbots/reference/wowstar-talent-builds.json",
        "reference/ascensionsidekick-level-builds.json",
        "../reference/ascensionsidekick-level-builds.json",
        "../../reference/ascensionsidekick-level-builds.json",
        "../mod-coa-playerbots/reference/ascensionsidekick-level-builds.json"
    };

    for (auto const& path : candidates)
    {
        if (std::filesystem::exists(path))
            return path;
    }
    return "";
}

// The wowstar reference file wraps the published builds in a provenance header and stores each
// build's allocation as {entry, rank}; the row level comes from the talent table. Builds whose
// allocation does not resolve against CoATalentData are dropped with a warning instead of
// silently creating an empty plan.
void LoadWowstarBuilds(boost::property_tree::ptree const& pt, std::string& provenance)
{
    auto source = pt.get_child_optional("source");
    if (source)
    {
        provenance = "url=" + source->get<std::string>("url", "?") +
            " siteVersion=" + source->get<std::string>("siteVersion", "?") +
            " fetchedAt=" + source->get<std::string>("fetchedAt", "?") +
            " sha256=" + source->get<std::string>("inputSha256", "?").substr(0, 16);
    }

    auto builds = pt.get_child_optional("builds");
    if (!builds)
        return;

    // wowstar publishes global spec row ids, while BotAI keys specs by (CoA class id, local
    // spec id); the ids differ for most classes, the English spec names match. Build a
    // name -> (classId, specId) index from the bot spec table and translate while loading so
    // plans land under the same key GetBuild()/ApplyBuildForLevel() look up.
    std::unordered_map<std::string, std::pair<uint8, uint32>> keyBySpecName;
    for (uint8 classId = 12; classId <= 32; ++classId)
        for (BotAI::SpecInfo const& spec : BotAI::GetAllSpecs(classId))
        {
            std::string name = spec.name ? spec.name : "";
            std::transform(name.begin(), name.end(), name.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            keyBySpecName.emplace(std::move(name), std::make_pair(classId, spec.specId));
        }

    uint32 dropped = 0;
    for (auto const& buildPair : *builds)
    {
        boost::property_tree::ptree const& node = buildPair.second;
        TalentBuild build;
        build.specId = node.get<uint32>("specId", 0);
        build.clsName = node.get<std::string>("classEn", "");
        build.specName = node.get<std::string>("specEn", "");
        build.role = node.get<std::string>("roleZh", node.get<std::string>("role", ""));
        std::string const buildId = node.get<std::string>("id", "");
        std::string const buildSource = node.get<std::string>("source", "");
        build.reference = "wowstar:" + buildId + (buildSource.empty() ? "" : " <" + buildSource + ">");

        auto picks = node.get_child_optional("picks");
        if (!picks || build.specId == 0)
        {
            ++dropped;
            continue;
        }

        for (auto const& pickPair : *picks)
        {
            TalentPick pick;
            pick.entryId = pickPair.second.get<uint32>("entry", 0);
            pick.rank = pickPair.second.get<uint8>("rank", 0);
            if (!pick.entryId || !pick.rank)
                continue;

            AscensionCompatData::CoATalentEntry const* entry = FindTalentEntry(pick.entryId);
            if (!entry)
                continue;

            pick.level = pickPair.second.get<uint8>("level", entry->RequiredLevel);
            pick.tree = 0;
            pick.spellId = ResolveTalentSpellId(pick.entryId, pick.rank);
            build.picks.push_back(pick);
        }

        std::string nameKey = build.specName;
        std::transform(nameKey.begin(), nameKey.end(), nameKey.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        auto keyItr = keyBySpecName.find(nameKey);
        if (keyItr != keyBySpecName.end())
        {
            build.classId = keyItr->second.first;
            build.specId = keyItr->second.second;
        }

        if (!build.classId || build.picks.empty())
        {
            ++dropped;
            continue;
        }

        // ApplyBuildForLevel stops at the first pick above the bot's level, so the plan must be
        // ordered by row level (the published file is ordered by the talent UI, not by level).
        std::stable_sort(build.picks.begin(), build.picks.end(),
            [](TalentPick const& a, TalentPick const& b) { return a.level < b.level; });

        s_builds[MakeBuildKey(build.classId, build.specId)] = std::move(build);
    }

    if (dropped)
        LOG_WARN("module.coa-playerbots", "BotTalentBuilds: dropped {} wowstar build(s) whose allocation does not resolve against the talent table.", dropped);
}

void LoadLegacyBuilds(boost::property_tree::ptree const& pt)
{
    for (auto const& pair : pt)
    {
        // Key format "{classId}:{specId}"
        std::string keyStr = pair.first;
        auto colonPos = keyStr.find(':');
        if (colonPos == std::string::npos)
            continue;

        uint8 classId = uint8(std::stoul(keyStr.substr(0, colonPos)));
        uint32 specId = uint32(std::stoul(keyStr.substr(colonPos + 1)));

        TalentBuild build;
        build.classId = classId;
        build.specId = specId;
        build.clsName = pair.second.get<std::string>("cls", "");
        build.specName = pair.second.get<std::string>("spec", "");
        build.role = pair.second.get<std::string>("role", "");
        build.reference = "ascensionsidekick-level-builds.json";

        if (auto picksOpt = pair.second.get_child_optional("picks"))
        {
            for (auto const& pickPair : *picksOpt)
            {
                TalentPick pick;
                pick.level = pickPair.second.get<uint8>("level", 0);
                pick.tree = pickPair.second.get<uint8>("tree", 0);
                pick.entryId = pickPair.second.get<uint32>("entry", 0);
                pick.rank = pickPair.second.get<uint8>("rank", 0);
                pick.spellId = ResolveTalentSpellId(pick.entryId, pick.rank);

                build.picks.push_back(pick);
            }
        }

        s_builds[MakeBuildKey(classId, specId)] = std::move(build);
    }
}
} // anonymous namespace

std::string s_referenceProvenance = "none";

void Initialize()
{
    std::lock_guard<std::mutex> lock(s_buildsMutex);
    if (s_initialized)
        return;

    std::string jsonPath = FindBuildsJsonPath();
    if (jsonPath.empty())
    {
        LOG_WARN("module.coa-playerbots", "BotTalentBuilds: could not locate a talent build reference file.");
        s_initialized = true;
        return;
    }

    try
    {
        boost::property_tree::ptree pt;
        boost::property_tree::read_json(jsonPath, pt);

        if (pt.get_child_optional("builds"))
            LoadWowstarBuilds(pt, s_referenceProvenance);
        else
            LoadLegacyBuilds(pt);

        // Picks resolve against mod-ascension-compat's talent table, which it loads from the client
        // DBCs in its own OnStartup. If that ever runs after this, every pick resolves to 0 and no bot
        // learns a single talent while this log still reads "loaded 70 builds" -- so say how many
        // resolved, and let ApplyBuildForLevel resolve lazily as a fallback.
        uint32 picks = 0;
        uint32 unresolved = 0;
        for (auto const& [key, build] : s_builds)
            for (TalentPick const& pick : build.picks)
            {
                ++picks;
                if (!pick.spellId)
                    ++unresolved;
            }

        LOG_INFO("module.coa-playerbots", "BotTalentBuilds: loaded {} talent builds from '{}' ({} picks, {} unresolved). Reference: {}",
            s_builds.size(), jsonPath, picks, unresolved, s_referenceProvenance);

        // Coverage self-check: say exactly which class:spec combos have no plan instead of letting
        // each bot's ApplyBuildForLevel fail silently later.
        uint32 covered = 0;
        uint32 known = 0;
        std::string missing;
        for (uint8 classId = 12; classId <= 32; ++classId)
        {
            for (BotAI::SpecInfo const& spec : BotAI::GetAllSpecs(classId))
            {
                ++known;
                if (s_builds.find(MakeBuildKey(classId, spec.specId)) != s_builds.end())
                {
                    ++covered;
                }
                else if (missing.size() < 700)
                {
                    missing += std::to_string(classId) + ":" + std::to_string(spec.specId) + " ";
                }
            }
        }

        LOG_INFO("module.coa-playerbots", "BotTalentBuilds: coverage {}/{} class:spec combos from the table; without a build: {}",
            covered, known, missing.empty() ? "none" : missing);
    }
    catch (std::exception const& ex)
    {
        LOG_ERROR("module.coa-playerbots", "BotTalentBuilds: exception parsing '{}': {}", jsonPath, ex.what());
    }

    s_initialized = true;
}

std::string ReferenceProvenance()
{
    if (s_referenceProvenance != "none")
        return s_referenceProvenance;
    for (auto const& [key, build] : s_builds)
        if (!build.reference.empty())
            return build.reference;
    return "none";
}

TalentBuild const* GetBuild(uint8 classId, uint32 specId)
{
    if (!s_initialized)
        Initialize();

    ++s_lookups;
    auto itr = s_builds.find(MakeBuildKey(classId, specId));
    if (itr != s_builds.end())
    {
        ++s_hits;
        if (s_lookups == s_hits + 250u)
            LOG_INFO("module.coa-playerbots", "BotTalentBuilds: lookup hit rate {}% ({} hits / {} lookups).",
                uint32(double(s_hits) * 100.0 / double(s_lookups)), s_hits.load(), s_lookups.load());
        return &itr->second;
    }

    // Say which spec has no build once per (class,spec) instead of a silent no-op for every bot.
    {
        std::lock_guard<std::mutex> lock(s_missMutex);
        if (s_missLogged.insert(MakeBuildKey(classId, specId)).second)
        {
            char const* specName = BotAI::GetSpecName(classId, specId);
            LOG_INFO("module.coa-playerbots", "BotTalentBuilds: no build for class {} spec {} '{}'; this spec keeps its starting talents only.",
                uint32(classId), specId, specName ? specName : "unknown");
        }
    }

    return nullptr;
}

namespace
{
    // A reference build is a real player's allocation: it spends every point that player had at 60,
    // which can leave one of the specialization's own core abilities unbought. The rotation profiles
    // are this repository's statement of what a spec must be able to cast (SPEC_VALIDATION_MATRIX.md
    // is generated from them), so a bot that cannot cast them reports "not known/resolvable" on every
    // attempt and opens fights with nothing but its auto-attack. Grant those roots through the same
    // budget-checked talent path a player uses, before the build spends the budget, so a core ability
    // is never the thing that falls off the end. Entries of another specialization are never taken:
    // SetTalentRank() refuses them by design.
    uint32 GrantMissingRotationRoots(Player* bot, uint8 classId, uint32 specId)
    {
        if (!bot || !specId)
            return 0;

        std::vector<uint32> roots;
        for (BotAI::CombatProfile const& profile : BotAI::ProfileRegistry::GetAllProfiles())
        {
            if (profile.classId != classId || profile.specId != specId)
                continue;
            for (BotAI::AbilityDescriptor const& ability : profile.abilities)
                if (ability.rootSpellId)
                    roots.push_back(ability.rootSpellId);
        }

        if (roots.empty())
            return 0;

        std::sort(roots.begin(), roots.end());
        roots.erase(std::unique(roots.begin(), roots.end()), roots.end());

        uint32 granted = 0;
        for (uint32 root : roots)
        {
            if (bot->HasSpell(root))
                continue;

            // A root can also arrive through the class rank ladder (503092 is learned at 60 by whoever
            // knows 500984), so any talent entry granting a spell of the same ladder counts.
            std::vector<uint32> wanted{ root };
            for (AscensionProgression::Rank const& rank : AscensionProgression::Ranks)
                if (rank.ClassId == classId && rank.SpellId == root && rank.FirstSpellId != root)
                    wanted.push_back(rank.FirstSpellId);

            AscensionCompatData::CoATalentEntry const* best = nullptr;
            for (uint32 want : wanted)
            {
                for (AscensionCompatData::CoATalentEntry const& entry : AscensionCompatData::CoATalentEntries)
                {
                    if (entry.ClassId != classId)
                        continue;
                    if (entry.SpecId && entry.SpecId != specId)
                        continue;
                    if (entry.RequiredLevel > bot->GetLevel())
                        continue;

                    bool grants = false;
                    for (uint8 rank = 0; rank < entry.SpellCount; ++rank)
                        if (entry.SpellIds[rank] == want)
                            grants = true;

                    if (!grants)
                        continue;

                    if (!best || std::tie(entry.TECost, entry.AECost, entry.RequiredLevel) <
                        std::tie(best->TECost, best->AECost, best->RequiredLevel))
                        best = &entry;
                }

                if (best)
                    break;
            }

            // Last resort. A reference build spends the whole budget that player had at 60, and some
            // rotation roots have no entry of this spec at all, so the budget-checked path can
            // legitimately refuse a root the profile declares as part of the spec's core loop. The
            // whitelist here is exactly the spec's profile descriptors -- not "learn everything" --
            // so a bot that would otherwise open every fight with nothing but auto-attack learns
            // that root directly, and the fallback is logged instead of staying invisible.
            auto learnDirectly = [&](std::string const& why)
            {
                bot->learnSpell(root, false);
                ++granted;
                LOG_INFO("module.coa-playerbots", "BotTalentBuilds: learned rotation root {} for '{}' directly (class {} spec {}; {})",
                    root, bot->GetName(), uint32(classId), specId, why);
            };

            if (!best)
            {
                learnDirectly("no talent entry of this spec grants it");
                continue;
            }

            std::string error;
            if (AscensionClassServiceBridge::SetTalentRank(bot, *best, 1, error))
            {
                ++granted;
                LOG_INFO("module.coa-playerbots", "BotTalentBuilds: granted rotation root {} to '{}' through talent entry {} (class {} spec {})",
                    root, bot->GetName(), best->EntryId, uint32(classId), specId);
            }
            else
            {
                learnDirectly(error);
            }
        }

        return granted;
    }
}
void ApplyBuildForLevel(Player* bot, uint8 toLevel)
{
    if (!bot || toLevel < 10)
        return;

    uint32 specId = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    if (!specId)
        specId = ChooseSpecForBot(bot);

    uint32 const grantedRoots = GrantMissingRotationRoots(bot, bot->getClass(), specId);

    TalentBuild const* build = GetBuild(bot->getClass(), specId);
    if (!build)
    {
        if (grantedRoots)
            LOG_INFO("module.coa-playerbots", "BotTalentBuilds: '{}' has no reference build for class {} spec {}, but {} rotation root(s) were granted",
                bot->GetName(), uint32(bot->getClass()), specId, grantedRoots);
        return;
    }
    uint8 maxPickLevel = std::min<uint8>(toLevel, 60);
    uint32 pointsSpent = 0;

    // The reference builds list their picks in the order a player took them, which is not the
    // order the trees accept them: a pick whose tab has not been funded yet is refused with
    // "invest more points in this tab first" even though the picks doing the funding are in the
    // same build further down the list. Applying the list again until a pass changes nothing lets
    // those picks land without depending on the list's order; picks that only the budget refuses
    // stay refused, so this converges instead of retrying forever.
    std::vector<TalentPick const*> pending;
    pending.reserve(build->picks.size());
    for (TalentPick const& pick : build->picks)
        if (pick.level <= maxPickLevel)
            pending.push_back(&pick);

    std::string lastError;
    while (!pending.empty())
    {
        std::vector<TalentPick const*> refused;
        refused.reserve(pending.size());

        for (TalentPick const* pick : pending)
        {
            AscensionCompatData::CoATalentEntry const* entry = FindTalentEntry(pick->entryId);
            if (!entry)
                continue;

            // Set through the real budget-checked path (AscensionClassServiceBridge::
            // SetTalentRank, see docs/core-patches.md's "Patch 3") instead of learnSpell()-ing
            // pick.spellId directly -- that used to bypass the class/spec talent-point budget
            // entirely and skip the in-memory active-spec bookkeeping
            // GetActiveSpecialization() depends on. A failure here (most commonly: this pick
            // costs more than this level's remaining budget) is expected for a bot below the
            // level a real player would have earned the points for, so it's skipped rather
            // than forced through -- but only after a later pass stops making progress.
            std::string error;
            if (AscensionClassServiceBridge::SetTalentRank(bot, *entry, pick->rank, error))
            {
                ++pointsSpent;
                continue;
            }

            refused.push_back(pick);
            lastError = std::move(error);
        }

        if (refused.size() == pending.size())
            break;

        pending.swap(refused);
    }

    // Roots that the specialization's tree gates behind its own tab investment could not be granted
    // before the build had funded that tab; the build has now spent what it spends, so try them once
    // more. Idempotent: every root already held is skipped, and a root the budget no longer covers is
    // simply reported as not known.
    if (build)
    {
        uint32 const grantedAfterBuild = GrantMissingRotationRoots(bot, bot->getClass(), specId);
        if (grantedAfterBuild)
            LOG_INFO("module.coa-playerbots", "BotTalentBuilds: granted {} more rotation root(s) to '{}' after its build (class {} spec {})",
                grantedAfterBuild, bot->GetName(), uint32(bot->getClass()), specId);
    }

    uint32 pointsSkipped = uint32(pending.size());

    if (pointsSkipped)
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotTalentBuilds: bot '{}' skipped {} of {} build pick(s) for spec {} at level {} ({})",
            bot->GetName(), pointsSkipped, pointsSpent + pointsSkipped, specId, toLevel, lastError);

    // Unrelated to the Ascension AE/TE point system above -- keeps the stock WotLK talent
    // UI from showing unspent points for a character that never spends them the normal way.
    uint32 totalEarned = bot->CalculateTalentsPoints();
    bot->SetFreeTalentPoints(totalEarned >= pointsSpent ? totalEarned - pointsSpent : 0);
}

uint32 ChooseRebornSpec(Player* bot)
{
    if (!bot)
        return 0;
    uint8 const classId = bot->getClass();
    uint32 const maxSpecs = (classId == CLASS_SHAMAN || classId == CLASS_WARLOCK || classId == CLASS_DRUID) ? 4 : 3;

    std::vector<BotRebornSpec::Option> options;
    for (uint32 spec = 1; spec <= maxSpecs; ++spec)
    {
        BotRole const role = BotAI::GetRoleForClassSpec(classId, spec);
        options.push_back({ spec, role == BotRole::Tank ? BotRebornSpec::Kind::Tank :
            role == BotRole::Healer ? BotRebornSpec::Kind::Healer : BotRebornSpec::Kind::Damage, 1 });
    }

    BotRebornSpec::Population population;
    for (Player* other : sBotMgr->GetOnlineBots())
    {
        if (!other || other == bot)
            continue;
        ++population.total;
        BotRole const role = BotAI::GetRole(other->GetGUID());
        if (role == BotRole::Tank)
            ++population.tanks;
        else if (role == BotRole::Healer)
            ++population.healers;
    }
    return BotRebornSpec::Choose(options, population, sConfigMgr->GetOption<float>("CoaBots.SpecBalance.TankTargetPct", 20.0f),
        sConfigMgr->GetOption<float>("CoaBots.SpecBalance.HealerTargetPct", 20.0f), bot->GetGUID().GetCounter());
}

bool ApplyRebornBuild(Player* bot)
{
    if (!bot || !bot->IsInWorld())
        return false;

    // Talent points start at level 10 on a Reborn realm (one point, then one per level: 51 at level 60).
    uint8 const level = bot->GetLevel();
    if (level < 10 || BotAI::GetBotRuleset(bot) != BotAI::BotRuleset::Reborn || !AscensionFreepick::HasFreepickBuild(bot))
        return true;
    // The core refuses a respec while dead or in combat; the caller tries again later.
    if (!bot->IsAlive() || bot->IsInCombat())
        return false;

    uint8 const classId = bot->getClass();
    uint32 const maxSpecs = (classId == CLASS_SHAMAN || classId == CLASS_WARLOCK || classId == CLASS_DRUID) ? 4 : 3;
    uint32 spec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    if (!spec || spec > maxSpecs)
    {
        // Same choice ApplyRebornBotSetup makes, for a bot that reached level 10 without one.
        spec = ChooseRebornSpec(bot);
        bot->UpdatePlayerSetting("core.ascension_active_spec", 0, spec);
    }

    RebornBuild const* build = FindRebornBuild(classId, spec);
    if (!build)
        return true;

    // The build lists each pick at the level that pays for it; the core keeps the picks valid for this level.
    std::vector<AscensionFreepick::GuideSpell> guide;
    guide.reserve(build->count);
    for (uint32 index = 0; index < build->count; ++index)
    {
        RebornPick const& pick = REBORN_PICKS[build->first + index];
        if (pick.level <= level)
            guide.push_back({ pick.spell, pick.level });
    }

    AscensionFreepick::UploadResult const result = AscensionFreepick::ApplyGuide(bot, guide, 0);
    std::string_view const outcome = result.Result ? result.Result : "";
    if (outcome == "CA_UPDATE_ENTRIES_OK")
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotTalentBuilds: Reborn bot '{}' (class {}, spec {}) spent {} talent point(s) at level {}.",
            bot->GetName(), uint32(classId), spec, guide.size(), uint32(level));
        return true;
    }
    if (outcome == "CA_UPDATE_ENTRIES_NO_DIFF")
        return true;

    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotTalentBuilds: Reborn bot '{}' (class {}, spec {}) could not apply its build at level {}: {} {} (entry {}, rank {}).",
        bot->GetName(), uint32(classId), spec, uint32(level), outcome, result.Learn ? result.Learn : "", result.EntryId, result.Rank);
    return false;
}

std::string DescribeBuildPicks(Player* bot)
{
    if (!bot)
        return "no bot";
    uint32 const specId = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    TalentBuild const* build = GetBuild(bot->getClass(), specId);
    if (!build)
        return "no build for class " + std::to_string(bot->getClass()) + " spec " + std::to_string(specId);

    std::string out = "build source: " + build->reference + " | reference: " + ReferenceProvenance() + "\n";
    out += "level " + std::to_string(bot->GetLevel()) + ", spec " + std::to_string(specId) + ", " + std::to_string(build->picks.size()) + " picks\n";
    for (TalentPick const& pick : build->picks)
    {
        if (pick.level > std::min<uint8>(bot->GetLevel(), 60))
            break;
        AscensionCompatData::CoATalentEntry const* entry = FindTalentEntry(pick.entryId);
        if (!entry)
        {
            out += "level " + std::to_string(pick.level) + " entry " + std::to_string(pick.entryId) + ": not in the talent table\n";
            continue;
        }
        std::string error;
        if (!AscensionClassServiceBridge::SetTalentRank(bot, *entry, pick.rank, error))
            out += "level " + std::to_string(pick.level) + " entry " + std::to_string(pick.entryId) + " rank " + std::to_string(pick.rank) + ": " + error + "\n";
    }
    return out;
}

uint32 ChooseSpecForBot(Player* bot)
{
    if (!bot)
        return 0;

    uint32 existingSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    if (existingSpec)
        return existingSpec;

    // A coa_bot_role row is the persistent answer owned by the rebalance/switch paths. Honouring
    // it first makes a rebalance survive restarts and keeps the live role equal to the declared
    // role; without a row the population heuristics below apply unchanged.
    BotRoleRoster::Assigned assigned;
    if (sConfigMgr->GetOption<bool>("CoaBots.RoleRoster.Enable", true) &&
        BotRoleRoster::Find(bot->GetGUID().GetCounter(), assigned))
    {
        BotRole targetRole = assigned.role == BotRoleRoster::Role::Tank ? BotRole::Tank
            : assigned.role == BotRoleRoster::Role::Healer ? BotRole::Healer
            : BotRole::Dps;
        uint32 rosterSpec = assigned.spec;
        if (!rosterSpec || BotAI::GetRoleForClassSpec(bot->getClass(), rosterSpec) != targetRole)
            rosterSpec = BotAI::FindSpecForRole(bot->getClass(), targetRole);
        if (rosterSpec && AscensionClassServiceBridge::SwitchSpecialization(bot, rosterSpec))
        {
            BotAI::SetRole(bot->GetGUID(), BotAI::GetRoleForClassSpec(bot->getClass(), rosterSpec));
            LOG_INFO("module.bot", "CoaBotSpec: roster -> {} spec {} for '{}' (class {}).",
                std::string(assigned.role == BotRoleRoster::Role::Tank ? "tank"
                    : assigned.role == BotRoleRoster::Role::Healer ? "healer" : "dps"),
                rosterSpec, bot->GetName(), uint32(bot->getClass()));
            return rosterSpec;
        }
        LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
            "BotTalentBuilds: roster row for '{}' unusable (role {}, spec {}); falling back to population balance.",
            bot->GetName(), std::string(BotRoleRoster::RoleName(assigned.role)), assigned.spec);
    }

    uint8 classId = bot->getClass();

    // Population role weighting: target 20% Tank, 20% Healer, 60% DPS
    std::vector<Player*> onlineBots = sBotMgr->GetOnlineBots();
    uint32 tankCount = 0;
    uint32 healerCount = 0;

    for (Player* otherBot : onlineBots)
    {
        if (!otherBot)
            continue;
        BotRole role = BotAI::GetRole(otherBot->GetGUID());
        if (role == BotRole::Tank)
            ++tankCount;
        else if (role == BotRole::Healer)
            ++healerCount;
    }

    uint32 chosenSpec = 0;
    size_t total = onlineBots.size();
    float tankTargetPct = sConfigMgr->GetOption<float>("CoaBots.SpecBalance.TankTargetPct", 20.0f);
    float healerTargetPct = sConfigMgr->GetOption<float>("CoaBots.SpecBalance.HealerTargetPct", 20.0f);

    // The role floors are derived from the same population target the Adaptive loop maintains,
    // so a 400-bot deployment decomposes into min(tankFloor) tanks + min(healerFloor) healers
    // and the rest DPS; a floor larger than the target is clamped instead of overshooting it.
    // The total never shrinks: when the bot's class cannot fill a planned floor slot, the slot
    // rolls to the next role (Tank -> Healer -> DPS) and is logged, rather than leaving a
    // population gap.
    uint32 const plannedTotal = sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.TargetOnline", 50);
    uint32 const minTanks = sConfigMgr->GetOption<uint32>("CoaBots.SpecBalance.MinTankCount", 10);
    uint32 const minHealers = sConfigMgr->GetOption<uint32>("CoaBots.SpecBalance.MinHealerCount", 10);
    BotComposition::Plan const rolePlan = BotComposition::Decompose(plannedTotal, minTanks, minHealers);

    if (rolePlan.tanks > 0 && tankCount < rolePlan.tanks)
    {
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Tank);
        if (chosenSpec)
            LOG_INFO("module.bot", "CoaBotSpec: role floor -> Tank (tanks {}/{} healers {}/{}, planned {} = {}/{}/{}, online {})",
                     tankCount, rolePlan.tanks, healerCount, rolePlan.healers, plannedTotal,
                     rolePlan.tanks, rolePlan.healers, rolePlan.dps, total);
        else
            LOG_INFO("module.bot", "CoaBotSpec: class {} cannot fill a Tank floor slot (tanks {}/{}); rolling the slot to Healer so the population does not shrink.",
                     uint32(classId), tankCount, rolePlan.tanks);
    }

    if (!chosenSpec && rolePlan.healers > 0 && healerCount < rolePlan.healers)
    {
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Healer);
        if (chosenSpec)
            LOG_INFO("module.bot", "CoaBotSpec: role floor -> Healer (tanks {}/{} healers {}/{}, planned {} = {}/{}/{}, online {})",
                     tankCount, rolePlan.tanks, healerCount, rolePlan.healers, plannedTotal,
                     rolePlan.tanks, rolePlan.healers, rolePlan.dps, total);
        else
            LOG_INFO("module.bot", "CoaBotSpec: class {} cannot fill a Healer floor slot (healers {}/{}); rolling the slot to DPS so the population does not shrink.",
                     uint32(classId), healerCount, rolePlan.healers);
    }

    if (!chosenSpec && total > 0 && float(tankCount) * 100.0f < tankTargetPct * float(total))
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Tank);

    if (!chosenSpec && total > 0 && float(healerCount) * 100.0f < healerTargetPct * float(total))
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Healer);

    if (!chosenSpec)
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Dps);

    if (!chosenSpec)
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Tank);

    if (!chosenSpec)
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Healer);

    if (chosenSpec)
    {
        // Through the real AscensionClassServiceBridge::SwitchSpecialization() (see
        // docs/core-patches.md's "Patch 3"), not a raw PlayerSetting write -- a raw write
        // never touched the in-memory active-spec map GetActiveSpecialization() reads, so
        // every spec-gated automatic talent grant silently never fired for a freshly
        // spec'd bot even though the PlayerSetting itself looked correct.
        if (!AscensionClassServiceBridge::SwitchSpecialization(bot, chosenSpec))
        {
            LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotTalentBuilds: SwitchSpecialization rejected spec {} for bot '{}' (class {}).",
                chosenSpec, bot->GetName(), uint32(classId));
            return 0;
        }

        BotRole role = BotAI::GetRoleForClassSpec(classId, chosenSpec);
        BotAI::SetRole(bot->GetGUID(), role);

        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotTalentBuilds: assigned spec {} ('{}') to bot '{}' (class {}, role {}).",
            chosenSpec, BotAI::GetSpecName(classId, chosenSpec) ? BotAI::GetSpecName(classId, chosenSpec) : "unknown",
            bot->GetName(), uint32(classId), uint32(role));
    }

    return chosenSpec;
}

} // namespace BotTalentBuilds
