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
#include "BotMgr.h"
#include "AscensionFreepick.h"
#include "BotRebornSpecChoice.h"
#include "ClassSpecRoles.h"
#include "engine/BotRuleset.h"
#include "Config.h"
#include "Log.h"
#include "Player.h"
#include "SpellMgr.h"
#include <algorithm>
#include <boost/bind/placeholders.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>

namespace BotTalentBuilds
{
namespace
{
std::unordered_map<uint32, TalentBuild> s_builds;
std::mutex s_buildsMutex;
bool s_initialized = false;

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

    std::vector<std::string> candidates = {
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
} // anonymous namespace

void Initialize()
{
    std::lock_guard<std::mutex> lock(s_buildsMutex);
    if (s_initialized)
        return;

    std::string jsonPath = FindBuildsJsonPath();
    if (jsonPath.empty())
    {
        LOG_WARN("module.coa-playerbots", "BotTalentBuilds: could not locate ascensionsidekick-level-builds.json.");
        s_initialized = true;
        return;
    }

    try
    {
        boost::property_tree::ptree pt;
        boost::property_tree::read_json(jsonPath, pt);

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

        LOG_INFO("module.coa-playerbots", "BotTalentBuilds: successfully loaded {} talent builds from '{}' ({} picks, {} unresolved).",
            s_builds.size(), jsonPath, picks, unresolved);
    }
    catch (std::exception const& ex)
    {
        LOG_ERROR("module.coa-playerbots", "BotTalentBuilds: exception parsing '{}': {}", jsonPath, ex.what());
    }

    s_initialized = true;
}

TalentBuild const* GetBuild(uint8 classId, uint32 specId)
{
    if (!s_initialized)
        Initialize();

    auto itr = s_builds.find(MakeBuildKey(classId, specId));
    if (itr != s_builds.end())
        return &itr->second;

    return nullptr;
}

void ApplyBuildForLevel(Player* bot, uint8 toLevel)
{
    if (!bot || toLevel < 10)
        return;

    uint32 specId = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    if (!specId)
        specId = ChooseSpecForBot(bot);

    TalentBuild const* build = GetBuild(bot->getClass(), specId);
    if (!build)
        return;

    uint8 maxPickLevel = std::min<uint8>(toLevel, 60);
    uint32 pointsSpent = 0;
    uint32 pointsSkipped = 0;

    for (TalentPick const& pick : build->picks)
    {
        if (pick.level > maxPickLevel)
            break;

        AscensionCompatData::CoATalentEntry const* entry = FindTalentEntry(pick.entryId);
        if (!entry)
            continue;

        // Set through the real budget-checked path (AscensionClassServiceBridge::
        // SetTalentRank, see docs/core-patches.md's "Patch 3") instead of learnSpell()-ing
        // pick.spellId directly -- that used to bypass the class/spec talent-point budget
        // entirely and skip the in-memory active-spec bookkeeping
        // GetActiveSpecialization() depends on. A failure here (most commonly: this pick
        // costs more than this level's remaining budget) is expected for a bot below the
        // level a real player would have earned the points for, so it's skipped rather
        // than forced through.
        std::string error;
        if (AscensionClassServiceBridge::SetTalentRank(bot, *entry, pick.rank, error))
            ++pointsSpent;
        else
            ++pointsSkipped;
    }

    if (pointsSkipped)
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotTalentBuilds: bot '{}' skipped {} of {} build pick(s) for spec {} at level {} (budget or other limit).",
            bot->GetName(), pointsSkipped, pointsSpent + pointsSkipped, specId, toLevel);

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

    std::string out = "level " + std::to_string(bot->GetLevel()) + ", spec " + std::to_string(specId) + ", " + std::to_string(build->picks.size()) + " picks\n";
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

    // Absolute role floors for a deployment of CoaBots.SpecBalance.MinTankCount + MinHealerCount
    // bots: the first logins fill the guaranteed tank/healer slots before the percentage
    // weighting starts handing out DPS. Checked before the percentages so a fresh 50-bot
    // deployment always ends up with the floor.
    uint32 minTanks = sConfigMgr->GetOption<uint32>("CoaBots.SpecBalance.MinTankCount", 10);
    uint32 minHealers = sConfigMgr->GetOption<uint32>("CoaBots.SpecBalance.MinHealerCount", 10);

    if (minTanks > 0 && tankCount < minTanks)
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Tank);

    if (!chosenSpec && minHealers > 0 && healerCount < minHealers)
        chosenSpec = BotAI::FindSpecForRole(classId, BotRole::Healer);

    if (chosenSpec)
        LOG_INFO("module.bot", "CoaBotSpec: role floor -> {} (tanks {}/{} healers {}/{}, online {})",
                 chosenSpec == BotAI::FindSpecForRole(classId, BotRole::Tank) ? "Tank" : "Healer",
                 tankCount, minTanks, healerCount, minHealers, total);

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
