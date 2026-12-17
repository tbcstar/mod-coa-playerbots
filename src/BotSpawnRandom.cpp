/*
 * mod-coa-playerbots
 *
 * Why cloning an existing character row instead of simulating the real character-creation
 * packet flow (Player::Create + CharacterCreateInfo, the path CharacterHandler.cpp's
 * HandleCharCreateOpcode uses): that path builds a level-1 character in a starting zone with
 * only base race/class starting gear -- correct for a real new player, but not what a bot
 * meant to be dropped into a group or the open world at level 80 needs, and driving it
 * headlessly (no real socket, no client-side model/appearance round trip) is a second proven
 * mechanism to build on top of, on top of the one BotMgr::SpawnBot already established for
 * logging existing characters in. Every one of this project's 21 custom classes already has
 * at least one hand-verified, fully-progressed level-80 test character (this session's combat
 * rotation work) sitting on a non-LOCAL account -- cloning one of those and only swapping
 * guid/account/name/race/gender gets a new bot everything a fresh Player::Create() character
 * would need mod-ascension-compat's own OnPlayerLogin repair hook to backfill anyway
 * (RepairStarterKit/SynchronizeProgression/SynchronizeProficiencies -- see AGENTS.md), for a
 * fraction of the engine surface this module would otherwise have to drive by hand.
 *
 * Synchronous by design: CharacterDatabase.Execute/Query here block the calling thread (the
 * world thread, for a console/GM command) until each statement completes. Fine for an admin
 * spinning up a batch of test/population bots on a dev realm with nobody else online; a large
 * batch (hundreds) will cause a visible tick hitch and should not be run casually against a
 * realm with real players connected. Making this properly async (a queued worker + per-bot
 * QueryCallback the way BotMgr::SpawnBot already does for login) is future work if that ever
 * becomes a real requirement.
 */

#include "BotStrings.h"
#include "BotSpawnRandom.h"
#include "BotClassPool.h"
#include "BotLevelBracketPolicy.h"
#include "BotGear.h"
#include "BotGearPolicy.h"
#include "BotPerformance.h"
#include "SpawnRoleFloor.h"
#include "AccountMgr.h"
#include "BotAI.h"
#include "BotMgr.h"
#include "BotNameData.h"
#include "engine/BotDebugLog.h"
#include "engine/BotRuleset.h"
#include "SpellMgr.h"
#include "BotProgression.h"
#include "BotRoleRoster.h"
#include "BotTaxi.h"
#include "BotTalentBuilds.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "ClassSpecRoles.h"
#include "BotCreateLoginGate.h"
#include "BotZoneProgression.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "World.h"
#include "AscensionFreepick.h"
#include "AscensionMysticEnchant.h"
#include "AscensionWildcard.h"
#include "AscensionWarcraftReborn.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <ctime>
#include <random>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Classes excluded from every bot spawning path. The list itself is parsed by BotClassPool so the
// spawner, the roster rebuild and the login paths all agree on what an excluded class is.
static std::unordered_set<uint8> GetExcludedBotClasses()
{
    return BotClassPool::Merge(sConfigMgr->GetOption<std::string>("AiPlayerbot.ExcludedBotClasses", ""),
        sConfigMgr->GetOption<std::string>("CoaBots.ExcludedBotClasses", ""));
}

static bool IsBotClassExcluded(uint8 classId)
{
    return GetExcludedBotClasses().count(classId) != 0;
}


namespace BotSpawn
{
bool IsValidBuildUuid(std::string const& id)
{
    if (id.size() != 36)
        return false;
    for (std::size_t i = 0; i < 36; ++i)
    {
        char const c = id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23)
        {
            if (c != '-')
                return false;
        }
        else
        {
            bool const hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!hex)
                return false;
        }
    }
    return true;
}

bool ValidateCustomSpawnParams(uint32 count, uint8 level, uint8 forcedClassId, uint32 forcedSpec,
    std::string const& requestedArchetype, std::string& errorOut)
{
    uint32 const maxCount = sConfigMgr->GetOption<uint32>("CoaBots.RandomSpawn.MaxCount", 1000) * 2;
    if (count == 0 || count > maxCount)
    {
        errorOut = Acore::StringFormat("invalid count {} (must be 1..{})", count, maxCount);
        return false;
    }

    uint8 const serverMaxLevel = uint8(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL));
    if (level == 0 || level > serverMaxLevel)
    {
        errorOut = Acore::StringFormat("invalid level {} (must be 1..{})", uint32(level), uint32(serverMaxLevel));
        return false;
    }

    BotAI::BotRuleset const ruleset = BotAI::GetServerRuleset();

    if (ruleset == BotAI::BotRuleset::Wildcard)
    {
        if (forcedClassId != 0 && forcedClassId != 10)
        {
            errorOut = Acore::StringFormat("class {} is not valid on Wildcard realm (only class 0 or 10 allowed)", uint32(forcedClassId));
            return false;
        }
        if (forcedSpec > 5)
        {
            errorOut = Acore::StringFormat("spec {} is not valid on Wildcard realm (must be 0..5)", forcedSpec);
            return false;
        }
        if (!requestedArchetype.empty())
        {
            if (!IsValidBuildUuid(requestedArchetype))
            {
                errorOut = Acore::StringFormat("malformed archetype UUID '{}'", requestedArchetype);
                return false;
            }
            CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_SEL_COA_BUILD_CREATOR_BY_ID);
            stmt->SetData(0, requestedArchetype);
            PreparedQueryResult checkRes = CharacterDatabase.Query(stmt);
            if (!checkRes)
            {
                errorOut = Acore::StringFormat("archetype UUID '{}' not found in coa_build_creator", requestedArchetype);
                return false;
            }
        }
    }
    else if (ruleset == BotAI::BotRuleset::Reborn)
    {
        if (!requestedArchetype.empty())
        {
            errorOut = "Wildcard archetype UUID is not valid on Warcraft Reborn realm";
            return false;
        }
        if (forcedClassId != 0 && ((forcedClassId < 1 || forcedClassId > 11) || forcedClassId == 10))
        {
            errorOut = Acore::StringFormat("class {} is not valid on Warcraft Reborn realm (only stock classes 1..9, 11 allowed)", uint32(forcedClassId));
            return false;
        }
        if (forcedSpec != 0)
        {
            if (forcedClassId == 0)
            {
                if (forcedSpec > 4)
                {
                    errorOut = Acore::StringFormat("spec {} is not valid on Warcraft Reborn realm (must be 1..4)", forcedSpec);
                    return false;
                }
            }
            else
            {
                uint32 const maxSpecs = (forcedClassId == CLASS_SHAMAN || forcedClassId == CLASS_WARLOCK || forcedClassId == CLASS_DRUID) ? 4 : 3;
                if (forcedSpec > maxSpecs)
                {
                    errorOut = Acore::StringFormat("spec {} is not valid for class {} on Warcraft Reborn realm (must be 1..{})", forcedSpec, uint32(forcedClassId), maxSpecs);
                    return false;
                }
            }
        }
    }
    else
    {
        if (!requestedArchetype.empty())
        {
            errorOut = "Wildcard archetype UUID is not valid on Conquest of Azeroth realm";
            return false;
        }
        if (forcedClassId != 0 && (forcedClassId < 12 || forcedClassId > 32))
        {
            errorOut = Acore::StringFormat("class {} is not valid on Conquest of Azeroth realm (only custom classes 12..32 allowed)", uint32(forcedClassId));
            return false;
        }
        if (forcedClassId != 0 && IsBotClassExcluded(forcedClassId))
        {
            errorOut = Acore::StringFormat("class {} is excluded from bot spawning by CoaBots.ExcludedBotClasses", uint32(forcedClassId));
            return false;
        }
        if (forcedSpec != 0 && forcedClassId != 0)
        {
            auto const specs = BotAI::GetAllSpecs(forcedClassId);
            bool found = false;
            for (auto const& s : specs)
            {
                if (s.specId == forcedSpec)
                {
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                errorOut = Acore::StringFormat("spec {} does not belong to class {} on Conquest of Azeroth realm", forcedSpec, uint32(forcedClassId));
                return false;
            }
        }
    }

    return true;
}

void ApplyWildcardBotSetup(Player* bot, uint8 level, std::string const& requestedBuildId)
{
    if (!bot)
        return;

    // 1. Ensure character game mode flag 64 (Wildcard) is set and Mystic Enchants are cleared
    CharacterDatabase.DirectExecute(
        "REPLACE INTO coa_character_gamemode (guid, gameMode) VALUES ({}, 64)",
        bot->GetGUID().GetCounter());
    AscensionMysticEnchant::ClearActivePreset(bot);

    bot->LearnDefaultSkills();

    // 2. Determine active specialization (1..5 in bot settings, 0..4 in Wildcard)
    uint32 specId = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    if (!specId || specId > 5)
    {
        specId = (bot->GetGUID().GetCounter() % 5) + 1;
        bot->UpdatePlayerSetting("core.ascension_active_spec", 0, specId);
        CharacterDatabase.DirectExecute(
            "REPLACE INTO character_settings (guid, source, data) VALUES ({}, 'core.ascension_active_spec', '{} ')",
            bot->GetGUID().GetCounter(), specId);
    }
    uint32 specIndex = specId - 1;
    bot->UpdatePlayerSetting("core.wildcard.spec", 0, specIndex);

    // 3. Map spec to target role mask:
    // spec 1 -> Tank (2), spec 2 -> Healer (4), spec 3/4/5 -> DPS (8)
    uint32 roleMask = (specId == 1) ? 2 : (specId == 2) ? 4 : 8;

    // 4. Query coa_build_creator for single coherent build matching the requested role
    uint32 chosenEntry = 0;
    std::string chosenId;
    std::string chosenName;
    uint32 chosenRoles = roleMask;
    uint32 chosenPrimaryStat = (specId == 1) ? 0 : (specId == 2) ? 4 : (specId == 4) ? 3 : 1;

    if (!requestedBuildId.empty())
    {
        if (!IsValidBuildUuid(requestedBuildId))
        {
            LOG_ERROR("module.coa-playerbots", "BotMgr: rejected malformed archetype UUID '{}' for bot '{}' (guid {})!",
                requestedBuildId, bot->GetName(), bot->GetGUID().GetCounter());
            return;
        }
        CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_SEL_COA_BUILD_CREATOR_BY_ID);
        stmt->SetData(0, requestedBuildId);
        PreparedQueryResult buildRes = CharacterDatabase.Query(stmt);
        if (buildRes)
        {
            Field* fields = buildRes->Fetch();
            chosenEntry = fields[0].Get<uint32>();
            chosenId = fields[1].Get<std::string>();
            chosenName = fields[2].Get<std::string>();
            chosenRoles = fields[3].Get<uint8>();
            chosenPrimaryStat = fields[4].Get<uint8>();
        }
        else
        {
            LOG_ERROR("module.coa-playerbots", "BotMgr: requested archetype '{}' not found in coa_build_creator for bot '{}' (guid {})!",
                requestedBuildId, bot->GetName(), bot->GetGUID().GetCounter());
            return;
        }
    }

    if (!chosenEntry)
    {
        QueryResult activeRes = CharacterDatabase.Query(
            "SELECT b.entry, b.id, b.name, b.roles, b.primary_stat FROM coa_build_creator_active a "
            "JOIN coa_build_creator b ON b.id = a.build_id "
            "WHERE a.guid = {} AND a.spec = {} LIMIT 1",
            bot->GetGUID().GetCounter(), specIndex);
        if (activeRes)
        {
            Field* fields = activeRes->Fetch();
            chosenEntry = fields[0].Get<uint32>();
            chosenId = fields[1].Get<std::string>();
            chosenName = fields[2].Get<std::string>();
            chosenRoles = fields[3].Get<uint8>();
            chosenPrimaryStat = fields[4].Get<uint8>();
        }
    }

    if (!chosenEntry)
    {
        QueryResult countRes = CharacterDatabase.Query(
            "SELECT COUNT(*) FROM coa_build_creator WHERE (roles & {}) != 0 AND needs_repairs = 0 AND owner_account = 0",
            roleMask);
        uint32 totalMatches = (countRes) ? (*countRes)[0].Get<uint32>() : 0;

        if (totalMatches > 0)
        {
            uint32 offset = bot->GetGUID().GetCounter() % totalMatches;
            QueryResult buildRes = CharacterDatabase.Query(
                "SELECT entry, id, name, roles, primary_stat FROM coa_build_creator "
                "WHERE (roles & {}) != 0 AND needs_repairs = 0 AND owner_account = 0 "
                "ORDER BY entry ASC LIMIT {}, 1",
                roleMask, offset);

            if (buildRes)
            {
                Field* fields = buildRes->Fetch();
                chosenEntry = fields[0].Get<uint32>();
                chosenId = fields[1].Get<std::string>();
                chosenName = fields[2].Get<std::string>();
                chosenRoles = fields[3].Get<uint32>();
                chosenPrimaryStat = fields[4].Get<uint32>();
            }
        }
    }

    if (!chosenEntry)
    {
        QueryResult anyBuildRes = CharacterDatabase.Query(
            "SELECT entry, id, name, roles, primary_stat FROM coa_build_creator "
            "WHERE (roles & {}) != 0 ORDER BY entry ASC LIMIT 1",
            roleMask);
        if (anyBuildRes)
        {
            Field* fields = anyBuildRes->Fetch();
            chosenEntry = fields[0].Get<uint32>();
            chosenId = fields[1].Get<std::string>();
            chosenName = fields[2].Get<std::string>();
            chosenRoles = fields[3].Get<uint8>();
            chosenPrimaryStat = fields[4].Get<uint8>();
        }
    }

    if (chosenEntry && !chosenId.empty())
    {
        std::vector<std::pair<uint32, uint8>> buildSpells;
        QueryResult spellRes = CharacterDatabase.Query(
            "SELECT spell, level FROM coa_build_creator_spell WHERE entry = {} ORDER BY slot ASC",
            chosenEntry);

        if (spellRes)
        {
            do
            {
                Field* fields = spellRes->Fetch();
                uint32 spellId = fields[0].Get<uint32>();
                uint32 reqLevel = fields[1].Get<uint32>();
                if (spellId)
                    buildSpells.push_back({ spellId, static_cast<uint8>(reqLevel) });
            } while (spellRes->NextRow());
        }

        AscensionWildcard::WildcardArchetypeResult res = AscensionWildcard::ApplyArchetypeBuild(
            bot, specIndex, chosenPrimaryStat, buildSpells, chosenId);

        if (!res.Success)
        {
            LOG_ERROR("module.coa-playerbots", "BotMgr: failed to apply archetype '{}' to bot '{}' (guid {}): {}",
                chosenId, bot->GetName(), bot->GetGUID().GetCounter(), res.Reason);
            return;
        }

        LOG_INFO("module.coa-playerbots", "BotMgr: Wildcard bot '{}' (guid {}) applied archetype '{}' (id: {}, roleMask: {}, primaryStat: {}, {} spells applied at lvl {} - result: {}).",
            bot->GetName(), bot->GetGUID().GetCounter(), chosenName, chosenId, chosenRoles, res.PrimaryStat, res.AppliedSpells, level, res.Reason);
    }
    else
    {
        LOG_WARN("module.coa-playerbots", "BotMgr: no valid archetype found for Wildcard bot '{}' (guid {}) - aborting setup.",
            bot->GetName(), bot->GetGUID().GetCounter());
        return;
    }

    bot->InitTalentForLevel();
    bot->SaveToDB(false, false);
}

namespace
{
struct RebornExtraSpell
{
    uint8 classId;
    uint8 level;
    uint32 spell;
};

#include "RebornExtraSpells.inc"
}



uint32 LearnRebornExtraSpells(Player* bot)
{
    if (!bot || BotAI::GetBotRuleset(bot) != BotAI::BotRuleset::Reborn)
        return 0;

    // The stock trainer table the setup reads leaves out part of what a Reborn trainer teaches (demons, pet spells,
    // poisons, stances, ...). Learned at the level a player could train them; a spell the bot knows is left alone.
    uint32 learned = 0;
    uint8 const classId = bot->getClass();
    uint8 const level = bot->GetLevel();
    for (RebornExtraSpell const& entry : REBORN_EXTRA_SPELLS)
    {
        if (entry.classId != classId || entry.level > level || bot->HasSpell(entry.spell) || !sSpellMgr->GetSpellInfo(entry.spell))
            continue;
        bot->learnSpell(entry.spell, false);
        ++learned;
    }
    return learned;
}

void ApplyRebornBotSetup(Player* bot, uint8 level, uint32 forcedSpec)
{
    if (!bot)
        return;

    bot->LearnDefaultSkills();

    uint8 classId = bot->getClass();

    // 1. Level-aware class ability progression:
    QueryResult trainerRes = WorldDatabase.Query(
        "SELECT DISTINCT ts.SpellId, ts.ReqLevel FROM trainer_spell ts "
        "JOIN trainer t ON t.Id = ts.TrainerId "
        "WHERE t.Type = 0 AND t.Requirement = {} AND ts.ReqLevel <= {} "
        "ORDER BY ts.ReqLevel ASC",
        classId, level);

    if (trainerRes)
    {
        do
        {
            Field* fields = trainerRes->Fetch();
            uint32 spellId = fields[0].Get<uint32>();
            uint32 reqLevel = fields[1].Get<uint32>();
            if (spellId && reqLevel <= level && sSpellMgr->GetSpellInfo(spellId))
            {
                bot->learnSpell(spellId, false);

                // Learn Reborn spell twin (+1100000 offset)
                uint32 twinId = spellId + 1100000;
                if (sSpellMgr->GetSpellInfo(twinId))
                    bot->learnSpell(twinId, false);
            }
        } while (trainerRes->NextRow());
    }

    LearnRebornExtraSpells(bot);

    // 2. Reborn Class Specializations and Non-Standard Roles:
    uint32 maxSpecs = (classId == CLASS_SHAMAN || classId == CLASS_WARLOCK || classId == CLASS_DRUID) ? 4 : 3;
    uint32 spec = forcedSpec;
    if (!spec || spec > maxSpecs)
    {
        spec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        if (!spec || spec > maxSpecs)
        {
            spec = BotTalentBuilds::ChooseRebornSpec(bot);
            if (!spec || spec > maxSpecs)
                spec = (bot->GetGUID().GetCounter() % maxSpecs) + 1;
        }
    }
    bot->UpdatePlayerSetting("core.ascension_active_spec", 0, spec);
    CharacterDatabase.DirectExecute(
        "REPLACE INTO character_settings (guid, source, data) VALUES ({}, 'core.ascension_active_spec', '{} ')",
        bot->GetGUID().GetCounter(), spec);

    auto learnTwin = [bot](uint32 sId) {
        if (sSpellMgr->GetSpellInfo(sId))
        {
            bot->learnSpell(sId, false);
            uint32 twin = sId + 1100000;
            if (sSpellMgr->GetSpellInfo(twin))
                bot->learnSpell(twin, false);
        }
    };

    // A. Shaman Spirit Guard Tank (spec 4)
    if (classId == CLASS_SHAMAN && spec == 4)
    {
        static const std::vector<std::pair<uint32, uint8>> shamanTankSpells = {
            { 8017, 1 }, { 8018, 8 }, { 8019, 16 }, { 10399, 24 }, { 16314, 34 }, { 16315, 44 }, { 16316, 54 },
            { 8042, 4 }, { 8044, 8 }, { 8045, 14 }, { 8046, 24 }, { 10412, 36 }, { 10413, 48 }, { 10414, 60 },
            { 324, 8 }, { 325, 16 }, { 905, 24 }, { 945, 32 }, { 8134, 40 }, { 10431, 48 }, { 10432, 56 },
            { 8071, 4 }, { 8154, 14 }, { 8155, 24 }, { 10406, 34 }, { 10407, 44 }, { 10408, 54 },
            { 8024, 20 }, { 8027, 30 }, { 8030, 40 },
            { 8160, 10 }, { 8161, 20 }, { 10442, 30 }
        };
        for (auto const& [sId, minLvl] : shamanTankSpells)
        {
            if (level >= minLvl)
                learnTwin(sId);
            else
            {
                bot->removeSpell(sId, SPEC_MASK_ALL, false);
                bot->removeSpell(sId + 1100000, SPEC_MASK_ALL, false);
            }
        }
        bot->SetSheath(SHEATH_STATE_MELEE);
    }
    // B. Warlock Dark Apotheosis Tank (spec 4)
    else if (classId == CLASS_WARLOCK && spec == 4)
    {
        constexpr uint32 DARK_APOTHEOSIS_FORM = 1154321;
        constexpr uint32 DEMONIC_SLASH = 1159674;
        constexpr uint32 DEMONIC_LEAP = 1161363;
        constexpr uint32 TWILIGHT_WARD = 1161294;
        constexpr uint32 PASSIVE_1 = 1154322;
        constexpr uint32 PASSIVE_2 = 1154323;

        if (level >= 10)
        {
            for (uint32 sId : { DARK_APOTHEOSIS_FORM, DEMONIC_SLASH, DEMONIC_LEAP, TWILIGHT_WARD, PASSIVE_1, PASSIVE_2 })
            {
                if (sSpellMgr->GetSpellInfo(sId))
                    bot->learnSpell(sId, false);
            }
            if (!bot->HasAura(DARK_APOTHEOSIS_FORM))
                bot->CastSpell(bot, DARK_APOTHEOSIS_FORM, true);
        }
    }
    // C. Druid Guardian Bear Tank (spec 4)
    else if (classId == CLASS_DRUID && spec == 4)
    {
        static const std::vector<std::pair<uint32, uint8>> bearSpells = {
            { 5487, 10 }, { 9634, 40 },
            { 6807, 10 }, { 779, 16 }, { 99, 10 }, { 6795, 10 }, { 5229, 12 }, { 22842, 36 }
        };
        for (auto const& [sId, minLvl] : bearSpells)
        {
            if (level >= minLvl)
                learnTwin(sId);
            else
            {
                bot->removeSpell(sId, SPEC_MASK_ALL, false);
                bot->removeSpell(sId + 1100000, SPEC_MASK_ALL, false);
            }
        }
        if (level >= 10 && !bot->HasAura(5487) && !bot->HasAura(9634))
            bot->CastSpell(bot, level >= 40 ? 9634 : 5487, true);
    }
    // D. Paladin Protection (spec 2)
    else if (classId == CLASS_PALADIN && spec == 2)
    {
        static const std::vector<std::pair<uint32, uint8>> protSpells = {
            { 20154, 1 }, { 465, 1 }, { 25780, 16 }, { 26573, 20 }, { 20925, 40 }
        };
        for (auto const& [sId, minLvl] : protSpells)
        {
            if (level >= minLvl)
                learnTwin(sId);
            else
            {
                bot->removeSpell(sId, SPEC_MASK_ALL, false);
                bot->removeSpell(sId + 1100000, SPEC_MASK_ALL, false);
            }
        }
        if (level >= 16 && !bot->HasAura(25780))
            bot->CastSpell(bot, 25780, true);
    }
    // E. Warrior Protection (spec 3)
    else if (classId == CLASS_WARRIOR && spec == 3)
    {
        static const std::vector<std::pair<uint32, uint8>> protSpells = {
            { 71, 10 }, { 355, 10 }, { 72, 12 }, { 6572, 14 }, { 2565, 16 }, { 1160, 14 }, { 23922, 40 }
        };
        for (auto const& [sId, minLvl] : protSpells)
        {
            if (level >= minLvl)
                learnTwin(sId);
            else
            {
                bot->removeSpell(sId, SPEC_MASK_ALL, false);
                bot->removeSpell(sId + 1100000, SPEC_MASK_ALL, false);
            }
        }
        if (level >= 10 && !bot->HasAura(71))
            bot->CastSpell(bot, 71, true);
    }

    // 3. Remove out-of-level trainer spells that may have lingered from template cloning
    QueryResult highLvlSpells = WorldDatabase.Query(
        "SELECT DISTINCT ts.SpellId FROM trainer_spell ts "
        "JOIN trainer t ON t.Id = ts.TrainerId "
        "WHERE t.Type = 0 AND t.Requirement = {} AND ts.ReqLevel > {}",
        classId, level);
    if (highLvlSpells)
    {
        do
        {
            uint32 sId = highLvlSpells->Fetch()[0].Get<uint32>();
            bot->removeSpell(sId, SPEC_MASK_ALL, false);
            bot->removeSpell(sId + 1100000, SPEC_MASK_ALL, false);
        } while (highLvlSpells->NextRow());
    }

    // 4. Guarantee no out-of-level class spells remain
    AscensionWarcraftReborn::ForgetClassSpellsAbove(bot, level);

    // 5. Apply validated Reborn Mystic Enchants
    std::vector<AscensionMysticEnchant::GuideEnchant> recommendedEnchants =
        AscensionMysticEnchant::RecommendEnchants(bot, 7);
    if (!recommendedEnchants.empty())
    {
        AscensionMysticEnchant::ApplyGuide(bot, recommendedEnchants, true);
    }

    bot->InitTalentForLevel();
    bot->SaveToDB(false, false);

    LOG_INFO("module.coa-playerbots", "BotMgr: Reborn bot '{}' (guid {}, class {}, spec {}) initialized at lvl {} with {} mystic enchants.",
        bot->GetName(), bot->GetGUID().GetCounter(), uint32(classId), spec, level, recommendedEnchants.size());
}

namespace
{
void ApplyFreshBotSetup(Player* bot, uint8 level, uint32 forcedSpec = 0, std::string const& requestedArchetype = "");

// Available races for bot spawning.
// Respects custom races switches and bot exclusion settings:
// - CoACustomRaces.Enable / CoACustomRaces.BotsEnable (coa_custom_races.conf)
// - CoaBots.CustomRaces.Enable (mod_coa_playerbots.conf)
// - AiPlayerbot.ExcludedBotRaces / CoaBots.ExcludedBotRaces
std::vector<uint8> GetValidBotRaces()
{
    bool customRacesEnabled = sConfigMgr->GetOption<bool>("CoACustomRaces.Enable", false)
                           && sConfigMgr->GetOption<bool>("CoACustomRaces.BotsEnable", false)
                           && sConfigMgr->GetOption<bool>("CoaBots.CustomRaces.Enable", true);

    std::string excludedStr = sConfigMgr->GetOption<std::string>("AiPlayerbot.ExcludedBotRaces", "")
        + "," + sConfigMgr->GetOption<std::string>("CoaBots.ExcludedBotRaces", "");

    std::unordered_set<uint8> excluded;
    if (!excludedStr.empty())
    {
        std::stringstream ss(excludedStr);
        std::string token;
        while (std::getline(ss, token, ','))
        {
            size_t start = token.find_first_not_of(" \t\r\n\"'");
            size_t end = token.find_last_not_of(" \t\r\n\"'");
            if (start != std::string::npos && end != std::string::npos)
            {
                std::string clean = token.substr(start, end - start + 1);
                if (!clean.empty())
                {
                    try {
                        size_t consumed = 0;
                        unsigned long race = std::stoul(clean, &consumed);
                        if (consumed == clean.size() && race > 0 && race <= 255)
                            excluded.insert(static_cast<uint8>(race));
                    } catch (...) {}
                }
            }
        }
    }

    std::vector<uint8> races;
    std::unordered_set<uint8> crashing;
    std::stringstream crashList(sConfigMgr->GetOption<std::string>("AiPlayerbot.CrashingBotRaces", "32,72,77,97"));
    std::string crashToken;
    while (std::getline(crashList, crashToken, ','))
    {
        try
        {
            size_t consumed = 0;
            unsigned long race = std::stoul(crashToken, &consumed);
            if (race > 0 && race <= 255 && crashToken.find_first_not_of(" \t\r\n", consumed) == std::string::npos)
                crashing.insert(static_cast<uint8>(race));
        }
        catch (...) { }
    }
    constexpr uint8 stockRaces[] = { 1, 2, 3, 4, 5, 6, 7, 8, 10, 11 };
    for (uint8 r : stockRaces)
        if (!excluded.count(r) && !crashing.count(r))
            races.push_back(r);

    if (customRacesEnabled)
    {
        static const std::unordered_set<uint8> defaultExpExclusions = {
            16, 19, 27, 32, 50, 52, 53, 65, 66, 67, 68, 69, 70, 71, 72, 74, 77, 80, 81
        };

        for (uint8 r = 12; r <= 128; ++r)
        {
            if (excluded.empty() && defaultExpExclusions.count(r))
                continue;
            if (excluded.count(r))
                continue;
            if (crashing.count(r))
                continue;

            if (sChrRacesStore.LookupEntry(r))
                races.push_back(r);
        }
    }

    return races;
}

std::mt19937& Rng()
{
    static std::mt19937 rng(std::random_device{}());
    return rng;
}

uint32 RandomInt(uint32 minInclusive, uint32 maxInclusive)
{
    std::uniform_int_distribution<uint32> dist(minInclusive, maxInclusive);
    return dist(Rng());
}

// Syllable-built pronounceable string. No longer used for character names (see GenerateLoreName);
// still used to make throwaway account passwords.
std::string GenerateRandomName()
{
    static constexpr std::array<char const*, 20> ONSETS = {
        "Th", "Br", "Cr", "Dr", "Gr", "Kr", "Fr", "Sh", "Sk", "Sn",
        "St", "Tr", "Vr", "Wr", "Zar", "Mor", "Kel", "Val", "Ral", "Bel"
    };
    static constexpr std::array<char const*, 10> VOWELS = { "a", "e", "i", "o", "u", "ae", "io", "ou", "ei", "ya" };
    static constexpr std::array<char const*, 16> CODAS = {
        "n", "r", "s", "th", "x", "l", "m", "d", "k", "rin", "dor", "las", "mir", "gar", "noth", "wyn"
    };

    uint32 syllables = RandomInt(2, 3);
    std::string name = ONSETS[RandomInt(0, ONSETS.size() - 1)];
    name += VOWELS[RandomInt(0, VOWELS.size() - 1)];
    for (uint32 i = 1; i < syllables; ++i)
    {
        name += CODAS[RandomInt(0, CODAS.size() - 1)];
        name += VOWELS[RandomInt(0, VOWELS.size() - 1)];
    }
    name += CODAS[RandomInt(0, CODAS.size() - 1)];

    // WotLK character names cap at 12 bytes -- rare with these sets, but a long onset plus
    // long codas can exceed it.
    if (name.size() > 12)
        name.resize(12);
    name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
    for (size_t i = 1; i < name.size(); ++i)
        name[i] = char(std::tolower(static_cast<unsigned char>(name[i])));
    return name;
}

// Lore names: "<First> <Last>" drawn from per-race pools (BotNameData.h), so orcs get orcish names
// and clan names, tauren get tauren family names, and so on. The surname is optional per race: races
// whose lore has no family names get a single first name. The server accepts a two-word name
// (ObjectMgr::CheckPlayerName); the pools are letters-only, 3-12 characters per word. Custom races
// resolve to their parent race's pool or their dedicated unique pool (BotNameData::ResolveNamingRace).
std::string GenerateLoreName(uint8 race, uint8 gender)
{
    uint8 effectiveRace = BotNameData::ResolveNamingRace(race);
    BotNameData::RacePools const* pools = &BotNameData::kRacePools[0];
    for (BotNameData::RacePools const& candidate : BotNameData::kRacePools)
    {
        if (candidate.race == effectiveRace)
        {
            pools = &candidate;
            break;
        }
    }
    BotNameData::NamePool const& firsts = gender == GENDER_FEMALE ? pools->female : pools->male;
    BotNameData::NamePool const& lasts = pools->surname;
    std::string name = firsts.names[RandomInt(0, firsts.count - 1)];
    // Races with no family names in canon (draenei, trolls) have an empty surname pool.
    if (lasts.count)
        name += std::string(" ") + lasts.names[RandomInt(0, lasts.count - 1)];
    return name;
}

// Companion characters are Chinese-named, per the server owner's rule that every bot carries the
// family name "时光" (Shiguang) and an ordinary two-character given name. The given-name matrix is
// 15 x 15 = 225 combinations, enough for the largest AutoLogin target; names are 4 characters
// (12 UTF-8 bytes) so they stay well inside the client's 48-byte name buffer and the server's
// MAX_PLAYER_NAME. CheckPlayerName accepts them because strict names are off on this realm
// (StrictPlayerNames = 0 -> East Asian strings are allowed, MinPlayerName = 2).
std::string GenerateChineseBotName()
{
    static constexpr std::array<char const*, 15> FIRST = {
        "子", "一", "亦", "以", "雨", "云", "书", "文", "晨", "清", "宁", "安", "知", "若", "思"
    };
    static constexpr std::array<char const*, 15> SECOND = {
        "安", "宁", "川", "泽", "舟", "辰", "远", "澈", "岚", "霜", "野", "歌", "澜", "霁", "望"
    };
    uint32 const index = RandomInt(0, uint32(FIRST.size() * SECOND.size()) - 1);
    return std::string("时光") + FIRST[index / SECOND.size()] + SECOND[index % SECOND.size()];
}

// Bots use GenerateChineseBotName; the lore-name pools stay only as a fallback for a realm whose
// strict-name config rejects East Asian characters, so a misconfigured server still gets bots and
// the "no valid unused name" error path is not hit.
std::string GenerateUniqueName(uint8 race, uint8 gender)
{
    for (uint32 attempt = 0; attempt < 100; ++attempt)
    {
        std::string candidate = attempt < 80 ? GenerateChineseBotName() : GenerateLoreName(race, gender);
        if (ObjectMgr::CheckPlayerName(candidate) == CHAR_NAME_SUCCESS &&
            !sCharacterCache->GetCharacterGuidByName(candidate))
            return candidate;
    }
    return {};
}

// A template's own race matters, not just its guid -- see CreateOneRandomBot's comment on why.
struct ClassTemplate
{
    uint32 guid = 0;
    uint8 race = 0;
};

// Up to one template per faction for a class, indexed by TeamId.
struct ClassTemplates
{
    std::array<ClassTemplate, 2> byTeam;
};

// Level-80 template characters per custom class (12-32) and faction, queried live rather than
// hardcoded so the pool tracks the test-character roster as it changes. Excludes account 1
// (LOCAL, the human player's own account -- see BotMgr.h's standing rule) and every bot-hosting
// account, so a population bot that reaches 80 can never become the template for the next one.
//
// Keeping one template per faction, not just the lowest guid per class, is what balances classes:
// with only one, a class existed for one faction alone, and 311 Horde bots were split across the
// five classes whose lowest-guid template happened to be Horde -- confirmed live at 52-75 bots each
// for those against 12-25 for everything else.
uint32 FindOrCreateBotAccount(std::string const& prefix, uint32 charactersPerAccount, ChatHandler* handler,
    BotCreationPolicy::Source source = BotCreationPolicy::Source::ImplicitSystem, bool inExplicitBatch = false);
ObjectGuid::LowType CreateBotClone(uint8 race, ChatHandler* handler, uint8 level, uint8 forcedClassId = 0,
    uint32 forcedSpec = 0, std::string const& requestedArchetype = "",
    BotCreationPolicy::Source source = BotCreationPolicy::Source::ImplicitSystem, bool inExplicitBatch = false);
std::string Zeros(uint32 count);

std::unordered_map<uint8, ClassTemplates> BuildClassTemplateRoster(bool allowTemplateSynthesis = false)
{
    std::unordered_set<uint32> botAccounts;
    // Registered companion accounts only: never "an account whose name happens to match the
    // prefix". A real player account is therefore never excluded from the template pool.
    for (uint32 accountId : BotMgr::GetRegisteredBotAccountIds())
        botAccounts.insert(accountId);

    BotAI::BotRuleset ruleset = BotAI::GetServerRuleset();
    std::string classFilter;
    std::vector<uint8> requiredClasses;

    if (ruleset == BotAI::BotRuleset::Reborn)
    {
        classFilter = "((class BETWEEN 1 AND 9) OR class = 11)";
        requiredClasses = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 11 };
    }
    else if (ruleset == BotAI::BotRuleset::Wildcard)
    {
        classFilter = "class = 10";
        requiredClasses = { 10 };
    }
    else // CoA
    {
        classFilter = "class BETWEEN 12 AND 32";
        std::unordered_set<uint8> excludedClasses = GetExcludedBotClasses();
        for (uint8 c = 12; c <= 32; ++c)
            if (!excludedClasses.count(c))
                requiredClasses.push_back(c);
    }

    uint8 serverMaxLevel = sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL);
    uint32 targetLevel = std::min<uint32>(serverMaxLevel, 80);

    std::unordered_map<uint8, ClassTemplates> roster;

    // 1. High-level templates first
    QueryResult result = CharacterDatabase.Query(
        "SELECT class, guid, race, account FROM characters WHERE account <> 1 AND level >= {} "
        "AND " + classFilter + " ORDER BY guid", targetLevel);

    // 2. Fallback: characters of any level
    if (!result)
    {
        result = CharacterDatabase.Query(
            "SELECT class, guid, race, account FROM characters WHERE account <> 1 "
            "AND " + classFilter + " ORDER BY level DESC, guid ASC");
    }

    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            if (botAccounts.count(fields[3].Get<uint32>()))
                continue;

            uint8 race = fields[2].Get<uint8>();
            size_t team = Player::TeamIdForRace(race) == TEAM_ALLIANCE ? 0 : 1;
            ClassTemplate& slot = roster[fields[0].Get<uint8>()].byTeam[team];
            if (!slot.guid)
                slot = ClassTemplate{ fields[1].Get<uint32>(), race };
        } while (result->NextRow());
    }

    // 3. Self-bootstrapping template synthesis: ONLY permitted during explicit admin spawn flows (PB-001).
    if (!allowTemplateSynthesis)
        return roster;

    uint32 charactersPerAccount = sWorld->getIntConfig(CONFIG_CHARACTERS_PER_ACCOUNT);
    for (uint8 classId : requiredClasses)
    {
        for (size_t team = 0; team < 2; ++team)
        {
            if (roster[classId].byTeam[team].guid != 0)
                continue;

            uint8 race = (team == 0) ? RACE_HUMAN : RACE_ORC;
            if (ruleset == BotAI::BotRuleset::CoA)
            {
                auto const validRaces = GetValidBotRaces();
                for (uint8 r : validRaces)
                {
                    if ((Player::TeamIdForRace(r) == TEAM_ALLIANCE ? 0 : 1) == team)
                    {
                        race = r;
                        break;
                    }
                }
            }

            uint32 botAccountId = FindOrCreateBotAccount(
                sConfigMgr->GetOption<std::string>("CoaBots.RandomSpawn.AccountPrefix", "CoaBotHost"),
                charactersPerAccount, nullptr, BotCreationPolicy::Source::ExplicitAdminCommand, true);
            if (!botAccountId)
                continue;

            ObjectGuid::LowType templateGuid = sObjectMgr->GetGenerator<HighGuid::Player>().Generate();
            std::string tmplName = GenerateUniqueName(race, 0);
            if (tmplName.empty())
                tmplName = "Tmpl" + std::to_string(classId) + "T" + std::to_string(team) + "G" + std::to_string(templateGuid % 10000);

            PlayerInfo const* pInfo = sObjectMgr->GetPlayerInfo(race, classId);
            if (!pInfo)
                pInfo = sObjectMgr->GetPlayerInfo(race, 1);

            uint32 mapId = pInfo ? pInfo->mapId : 0;
            uint32 zoneId = pInfo ? pInfo->areaId : 0;
            float posX = pInfo ? pInfo->positionX : 0.0f;
            float posY = pInfo ? pInfo->positionY : 0.0f;
            float posZ = pInfo ? pInfo->positionZ : 0.0f;
            float ori = pInfo ? pInfo->orientation : 0.0f;

            CharacterDatabase.DirectExecute(
                "INSERT INTO characters (guid, account, name, race, class, gender, level, xp, money, "
                "position_x, position_y, position_z, map, orientation, taximask, exploredZones, knownTitles, innTriggerId) "
                "VALUES ({}, {}, '{}', {}, {}, 0, 1, 0, 0, {}, {}, {}, {}, {}, '{}', '{}', '{}', 0)",
                templateGuid, botAccountId, tmplName, uint32(race), uint32(classId),
                posX, posY, posZ, mapId, ori, Zeros(14), Zeros(128), Zeros(6));

            CharacterDatabase.DirectExecute(
                "INSERT INTO character_homebind (guid, mapId, zoneId, posX, posY, posZ) "
                "VALUES ({}, {}, {}, {}, {}, {})",
                templateGuid, mapId, zoneId, posX, posY, posZ);

            sCharacterCache->AddCharacterCacheEntry(ObjectGuid::Create<HighGuid::Player>(templateGuid),
                botAccountId, tmplName, 0, race, classId, 1);

            roster[classId].byTeam[team] = ClassTemplate{ templateGuid, race };
            LOG_INFO("module.coa-playerbots", "BotMgr: synthesized starter template for class {} team {} race {} (guid {}).",
                uint32(classId), uint32(team), uint32(race), templateGuid);
        }
    }

    return roster;
}

std::unordered_map<uint8, ClassTemplates> const& GetClassTemplateRoster(bool refresh = false,
    bool allowTemplateSynthesis = false)
{
    static std::unordered_map<uint8, ClassTemplates> cachedRoster;
    if (refresh || cachedRoster.empty())
        cachedRoster = BuildClassTemplateRoster(allowTemplateSynthesis);
    return cachedRoster;
}

// Cached column list for the `characters` table, fetched once per server run. Cloning a row
// while overriding a handful of columns means naming every column explicitly in the INSERT
// (guid is a real primary key, not auto-increment, so a plain `INSERT ... SELECT *` from an
// existing row always collides on it) -- reading the list live avoids hand-maintaining an
// ~80-entry copy that would silently rot the moment the schema changes.
std::vector<std::string> const& CharacterColumns()
{
    static std::vector<std::string> columns = []
    {
        std::vector<std::string> cols;
        QueryResult result = CharacterDatabase.Query("SHOW COLUMNS FROM characters");
        if (result)
        {
            do
            {
                cols.push_back(result->Fetch()[0].Get<std::string>());
            } while (result->NextRow());
        }
        return cols;
    }();
    return columns;
}

uint32 s_lastBotAccountIndex = 1;
std::string s_cachedBotAccountPrefix;
bool s_botAccountLookupInitialized = false;

// Finds an existing "<prefix>N" account with room under CharactersPerAccount, or creates the
// next one in sequence. Bots need their own accounts -- never account 1, and account 2's own
// pool is small and shared with hand-made test characters -- so a large batch has somewhere
// to keep going once any single account fills up.
uint32 FindOrCreateBotAccount(std::string const& prefix, uint32 charactersPerAccount, ChatHandler* handler,
    BotCreationPolicy::Source source, bool inExplicitBatch)
{
    BotCreationPolicy::Decision const policy =
        BotCreationPolicy::Evaluate(source, handler != nullptr, inExplicitBatch, sBotMgr->BotsEnabled());
    if (!policy.allowed)
    {
        LOG_ERROR("module.coa-playerbots",
            "BotSpawn: blocked bot account creation (source={}, reason={}).",
            BotCreationPolicy::SourceName(source), policy.reason);
        return 0;
    }

    if (!s_botAccountLookupInitialized || s_cachedBotAccountPrefix != prefix)
    {
        s_botAccountLookupInitialized = true;
        s_cachedBotAccountPrefix = prefix;
        s_lastBotAccountIndex = 1;

        // Discover the highest existing account index in a single query rather than sequentially
        // probing every full account from 1..N with individual synchronous queries.
        QueryResult result = LoginDatabase.Query(
            "SELECT username FROM account WHERE username LIKE '{}%'", prefix);
        if (result)
        {
            uint32 maxN = 1;
            do
            {
                std::string uname = (*result)[0].Get<std::string>();
                if (uname.size() > prefix.size())
                {
                    char* end = nullptr;
                    unsigned long val = std::strtoul(uname.c_str() + prefix.size(), &end, 10);
                    if (end != uname.c_str() + prefix.size() && *end == '\0')
                    {
                        if (val > maxN && val <= 10000)
                            maxN = uint32(val);
                    }
                }
            } while (result->NextRow());
            s_lastBotAccountIndex = maxN;
        }
    }

    for (uint32 offset = 0; offset < 10000; ++offset)
    {
        uint32 n = ((s_lastBotAccountIndex - 1 + offset) % 10000) + 1;
        std::string username = prefix + std::to_string(n);
        uint32 accountId = AccountMgr::GetId(username);
        if (!accountId)
        {
            std::string password = GenerateRandomName() + std::to_string(RandomInt(1000, 9999));
            if (sAccountMgr->CreateAccount(username, password) != AOR_OK)
            {
                if (handler)
                    handler->PSendSysMessage(BotStrings::Tr("BotMgr: failed to create bot-hosting account '{}'."), username);
                continue;
            }
            // AccountMgr::CreateAccount queues its INSERT on the login DB's async worker pool
            // rather than writing it synchronously, so a GetId() called immediately afterward
            // can still see nothing -- retry briefly rather than assume creation failed.
            for (uint32 attempt = 0; attempt < 20 && !accountId; ++attempt)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
                accountId = AccountMgr::GetId(username);
            }
            if (!accountId)
            {
                if (handler)
                    handler->PSendSysMessage(
                        BotStrings::Tr("BotMgr: created bot-hosting account '{}' but it never became visible, giving up on it."),
                        username);
                continue;
            }
            if (handler)
                handler->PSendSysMessage(BotStrings::Tr("BotMgr: created bot-hosting account '{}' (id {})."), username, accountId);
            // Structural bot-account boundary: from this point the account is a companion
            // account, and only registered accounts can ever be spawned or controlled.
            BotMgr::RegisterBotAccount(accountId, "random-spawn");
            s_lastBotAccountIndex = n;
            return accountId;
        }
        if (AccountMgr::GetCharactersCount(accountId) < charactersPerAccount)
        {
            // Reusing an existing bot-hosting account: the username was built from the module's
            // own prefix+digits convention, and this loop only ever looks at such names, so the
            // account is module-created -- register it now so the spawn guards below accept it.
            // (Accounts created in this run are registered at creation time above.)
            BotMgr::RegisterBotAccount(accountId, "random-spawn-reuse");
            s_lastBotAccountIndex = n;
            return accountId;
        }
    }
    return 0;
}

// Clones one `characters` row (guid/account/name/race/gender/online/at_login overridden,
// everything else -- level, gear, spells, position -- inherited from the template) plus its
// `character_homebind` row (needed for hearthstone/recall and death handling; every existing
// test-bot character has one). Name is our own letters-only generated string, so no escaping
// beyond simple quoting is needed.
ObjectGuid::LowType CloneCharacter(uint32 templateGuid, uint32 accountId, std::string const& name,
    uint8 race, uint8 gender, std::vector<std::pair<std::string, std::string>> const& overrides = {})
{
    std::vector<std::string> const& columns = CharacterColumns();
    ObjectGuid::LowType newGuid = sObjectMgr->GetGenerator<HighGuid::Player>().Generate();

    std::ostringstream insertCols;
    std::ostringstream selectVals;
    for (std::string const& col : columns)
    {
        insertCols << "`" << col << "`,";
        auto overrideItr = std::find_if(overrides.begin(), overrides.end(),
            [&col](std::pair<std::string, std::string> const& entry) { return entry.first == col; });
        if (overrideItr != overrides.end())
            selectVals << overrideItr->second << ",";
        else if (col == "guid")
            selectVals << newGuid << ",";
        else if (col == "account")
            selectVals << accountId << ",";
        else if (col == "name")
            selectVals << "'" << name << "',";
        else if (col == "race")
            selectVals << uint32(race) << ",";
        else if (col == "gender")
            selectVals << uint32(gender) << ",";
        else if (col == "online")
            selectVals << "0,";
        else if (col == "at_login")
            selectVals << "0,";
        // Confirmed live: a bot cloned from a template character that had been left with
        // `.gm on` (extra_flags & PLAYER_EXTRA_GM_ON) toggled at its last logout inherited that
        // bit forever, making the resulting bot silently un-invitable by anyone -- HandleGroupInviteOpcode
        // refuses to invite a GM-flagged target unless the inviter is also a GM, sending back the
        // exact same "Cannot find player" the client shows for a genuinely nonexistent name (no
        // server-side error either), so this looked identical to a random-invite bug for a long
        // time. A bot should never carry any of this column's runtime toggles (GM mode, GM
        // invisibility, taxi-cheat, decline-group-invites, etc.) regardless of what its template
        // happened to have set, so it's zeroed here the same way `online`/`at_login` already are.
        else if (col == "extra_flags")
            selectVals << "0,";
        else if (col == "creation_date")
            selectVals << "NOW(),";
        else if (col == "deleteInfos_Account" || col == "deleteInfos_Name" || col == "deleteDate")
            selectVals << "NULL,";
        else
            selectVals << "`" << col << "`,";
    }
    std::string insertColsStr = insertCols.str();
    insertColsStr.pop_back();
    std::string selectValsStr = selectVals.str();
    selectValsStr.pop_back();

    // DirectExecute, not Execute: the plain Execute() overloads always queue onto the async
    // worker pool regardless of name -- confirmed live the hard way, spawning 100 bots in a
    // row put all 100 on the same account because FindOrCreateBotAccount's very next
    // GetCharactersCount() check kept racing ahead of these inserts actually landing, so the
    // count it saw never caught up to CharactersPerAccount. DirectExecute runs synchronously
    // on the calling thread, so by the time this function returns the row genuinely exists.
    CharacterDatabase.DirectExecute("INSERT INTO characters (" + insertColsStr + ") SELECT " + selectValsStr +
        " FROM characters WHERE guid = " + std::to_string(templateGuid));

    CharacterDatabase.DirectExecute(
        "INSERT INTO character_homebind (guid, mapId, zoneId, posX, posY, posZ) "
        "SELECT {}, mapId, zoneId, posX, posY, posZ FROM character_homebind WHERE guid = {}",
        newGuid, templateGuid);

    // core.ascension_active_spec (mod-ascension-compat's PlayerSetting, read by
    // ClassSpecRoles/BotAI::GetRole to pick a bot's tank/healer/dps role) lives here, not on
    // the `characters` row above -- without this copy every cloned bot silently reverts to
    // specId 0 ("unknown"), which GetRoleForClassSpec always treats as Dps. Confirmed live:
    // a 100-bot spawnrandom batch had zero tanks/healers among them, breaking QuickFillGroup
    // for any of them (found while investigating a "quick fill only got 2 people" report --
    // the bots it *did* find were all it could find, all Dps by this same cause). Copies every
    // setting, not just the spec one, on the same "don't hand-pick which columns matter"
    // reasoning as the full-row `characters` clone above.
    CharacterDatabase.DirectExecute(
        "INSERT INTO character_settings (guid, source, data) "
        "SELECT {}, source, data FROM character_settings WHERE guid = {}",
        newGuid, templateGuid);

    return newGuid;
}
}

namespace
{
// Confirmed live: creating and logging in 1000 bots back-to-back in one synchronous burst
// crashed the worldserver outright (process just gone, no crash dump -- consistent with the OS
// killing it under a resource spike, not a normal engine-level crash). These throttle constants
// spread that same work across real wall-clock time instead -- gentle enough that even the
// configured MaxCount (1000) shouldn't reproduce it, without making a small request (a handful
// of bots) feel slow.
uint32 RandomSpawnBatchSize() { return sConfigMgr->GetOption<uint32>("CoaBots.RandomSpawn.BatchSize", 5); }
uint32 RandomSpawnIntervalMs() { return sConfigMgr->GetOption<uint32>("CoaBots.RandomSpawn.BatchIntervalMs", 500); }

uint32 g_pendingRandomBotCount = 0;
uint32 g_pendingRandomBotRequested = 0;

// Running role count of the run being created right now (see SpawnRoleFloor.h). RollSpecForClass
// reads and updates it, SpawnRandomBots starts it and ProcessPendingRandomBotSpawns reports it.
BotSpawnRoleFloor::Counters g_spawnRun;
uint32 g_pendingRandomBotCreated = 0;
uint32 g_pendingRandomBotThrottleMs = 0;

// Creating a character and then logging it in writes `characters` and `character_inventory` rows
// back to back. Several of those in flight at once deadlock each other under MySQL's default
// REPEATABLE-READ isolation: `REPLACE INTO character_inventory` takes next-key locks on
// (guid, bag, slot) while a concurrent `UPDATE characters` holds a row lock on the neighbouring
// character id. Only the burst triggers it -- steady-state play never does -- so the fix is to
// serialise the burst: a create/login may only start once the character database has finished
// every statement the previous one queued. CoaBots.Spawn.CreateLoginConcurrency = 1 (default) is
// strict serialisation; raising it lets that many create/login bursts overlap again.
uint32 g_createLoginsInFlight = 0;
std::time_t g_lastCreateLoginStart = 0;

uint32 CreateLoginConcurrency()
{
    return std::max<uint32>(1, sConfigMgr->GetOption<uint32>("CoaBots.Spawn.CreateLoginConcurrency", 1));
}

bool CanStartCreateLogin()
{
    std::time_t const now = std::time(nullptr);
    if (g_createLoginsInFlight && g_lastCreateLoginStart && now - g_lastCreateLoginStart > 120)
    {
        LOG_WARN("module.coa-playerbots",
            "BotMgr: dropping the wait for {} create/login burst(s) after 120s so spawning can continue.",
            g_createLoginsInFlight);
        g_createLoginsInFlight = 0;
    }

    // Strict serialisation: the previous character's creation, first login and starter-gear writes
    // must have been applied before the next one starts (see BotCreateLoginGate.h).
    return BotCreateLoginGate::ShouldStart(
        g_createLoginsInFlight, CreateLoginConcurrency(), CharacterDatabase.QueueSize());
}

void BeginCreateLogin()
{
    ++g_createLoginsInFlight;
    g_lastCreateLoginStart = std::time(nullptr);
}

void SettleCreateLogin()
{
    if (g_createLoginsInFlight)
        --g_createLoginsInFlight;
}
}

bool PrepareNameForLogin(uint32 guid, uint32 accountId)
{
    if (!BotMgr::IsBotAccountId(accountId))
        return true;
    QueryResult result = CharacterDatabase.Query("SELECT name, race, gender, at_login FROM characters WHERE guid={} AND account={}", guid, accountId);
    if (!result)
        return false;
    Field* fields = result->Fetch();
    std::string oldName = fields[0].Get<std::string>();
    if (ObjectMgr::CheckPlayerName(oldName) == CHAR_NAME_SUCCESS && !(fields[3].Get<uint16>() & AT_LOGIN_RENAME))
        return true;
    std::string name = GenerateUniqueName(fields[1].Get<uint8>(), fields[2].Get<uint8>());
    if (name.empty())
        return false;
    CharacterDatabase.DirectExecute("UPDATE characters SET name='{}', at_login=at_login & ~{} WHERE guid={} AND account={}",
        name, uint32(AT_LOGIN_RENAME), guid, accountId);
    QueryResult saved = CharacterDatabase.Query("SELECT name, at_login FROM characters WHERE guid={} AND account={}", guid, accountId);
    if (!saved || saved->Fetch()[0].Get<std::string>() != name || (saved->Fetch()[1].Get<uint16>() & AT_LOGIN_RENAME))
        return false;
    sCharacterCache->UpdateCharacterData(ObjectGuid::Create<HighGuid::Player>(guid), name);
    LOG_INFO("module.coa-playerbots", "BotSpawn: repaired rejected companion name '{}' to '{}' for guid {}", oldName, name, guid);
    return true;
}

void SpawnRandomBots(uint32 requestedCount, ChatHandler* handler)
{
    if (!sBotMgr->BotsEnabled())
    {
        if (handler)
            handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
        return;
    }

    uint32 defaultCount = sConfigMgr->GetOption<uint32>("CoaBots.RandomSpawn.DefaultCount", 10);
    uint32 maxCount = sConfigMgr->GetOption<uint32>("CoaBots.RandomSpawn.MaxCount", 1000);

    uint32 count = requestedCount ? requestedCount : defaultCount;
    if (count > maxCount)
    {
        if (handler)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: clamping requested {} bots to the configured max of {} (CoaBots.RandomSpawn.MaxCount)."),
                count, maxCount);
        count = maxCount;
    }
    if (count == 0)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: nothing to do (count is 0)."));
        return;
    }

    // Fail fast on a broken setup up front, rather than queuing a batch that would just fail
    // bot-by-bot once ProcessPendingRandomBotSpawns starts draining it.
    if (GetClassTemplateRoster(true, true).empty())
    {
        if (handler)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: no usable template characters found (need at least one template character "
                "per class, not on account 1)."));
        return;
    }
    if (CharacterColumns().empty())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: could not read the characters table schema, aborting."));
        return;
    }

    if (handler)
    {
        if (g_pendingRandomBotCount)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: {} bot(s) already queued from an earlier request -- adding {} more to that queue."),
                g_pendingRandomBotCount, count);
        else
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: queued {} bot(s) for gradual spawn ({} every {}ms -- watch Server.log for progress). "
                "Spawning a large batch all at once used to crash the server."),
                count, RandomSpawnBatchSize(), RandomSpawnIntervalMs());
    }

    // A fresh run starts its own counters; adding to an unfinished queue keeps them.
    if (!g_pendingRandomBotCount)
        g_spawnRun = BotSpawnRoleFloor::Counters{};
    g_spawnRun.total += count;

    g_pendingRandomBotCount += count;
    g_pendingRandomBotRequested += count;
}

void ProcessPendingRandomBotSpawns(uint32 diff)
{
    if (!sBotMgr->BotsEnabled())
    {
        g_pendingRandomBotCount = 0;
        g_pendingRandomBotRequested = 0;
        return;
    }

    if (!g_pendingRandomBotCount)
        return;

    if (g_pendingRandomBotThrottleMs > diff)
    {
        g_pendingRandomBotThrottleMs -= diff;
        return;
    }
    g_pendingRandomBotThrottleMs = RandomSpawnIntervalMs();

    bool autoLogin = sConfigMgr->GetOption<bool>("CoaBots.RandomSpawn.AutoLogin", true);
    uint32 thisBatch = std::min(g_pendingRandomBotCount, RandomSpawnBatchSize());
    std::vector<uint8> const validRaces = GetValidBotRaces();
    if (validRaces.empty())
    {
        LOG_ERROR("module.coa-playerbots", "BotMgr: no races allowed by bot race configuration; random spawn cancelled.");
        g_pendingRandomBotCount = g_pendingRandomBotCreated = g_pendingRandomBotRequested = 0;
        return;
    }

    uint32 started = 0;
    for (uint32 i = 0; i < thisBatch; ++i)
    {
        if (!CanStartCreateLogin())
            break;

        // A single failed race pick (e.g. no template of that specific race's faction exists
        // yet) isn't a broken setup -- retry this one slot with freshly rolled races a few times
        // before counting it as a real failure, rather than either wasting the slot or aborting
        // the whole queue over what's often just an empty faction in the current template roster.
        ObjectGuid::LowType newGuid = 0;
        constexpr uint32 MAX_RACE_ATTEMPTS = 10;
        for (uint32 attempt = 0; attempt < MAX_RACE_ATTEMPTS && !newGuid; ++attempt)
        {
            uint8 race = validRaces[RandomInt(0, validRaces.size() - 1)];
            newGuid = CreateBotClone(race, nullptr, 0, 0, 0, "", BotCreationPolicy::Source::ExplicitAdminCommand, true);
        }

        if (!newGuid)
        {
            LOG_ERROR("module.coa-playerbots",
                "BotMgr: gradual spawn failed to create a bot after {} attempts ({} still queued) -- giving "
                "up on the rest of this batch rather than spinning on a broken setup.",
                MAX_RACE_ATTEMPTS, g_pendingRandomBotCount - i);
            g_pendingRandomBotCount = 0;
            g_pendingRandomBotCreated = 0;
            g_pendingRandomBotRequested = 0;
            return;
        }

        ++g_pendingRandomBotCreated;
        ++started;
        BeginCreateLogin();
        if (autoLogin)
            // CloneCharacter never copies character_inventory/item_instance (cloning item guids
            // across characters would be its own can of worms -- see CloneCharacter's comment),
            // so a cloned bot starts with zero gear regardless of its template's own equipment.
            // Same fix as spawnleveled: hand it real level-appropriate gear via ApplyFreshBotSetup
            // instead of leaving it naked. Every spawnrandom bot is level 80 (see CreateBotClone).
            sBotMgr->SpawnBot(newGuid, nullptr, [](Player* bot)
            {
                ApplyFreshBotSetup(bot, 80);
                SettleCreateLogin();
            });
        else
            // Creation alone still writes `characters`; let the gate see this one finished.
            SettleCreateLogin();
    }

    if (!started)
    {
        g_pendingRandomBotThrottleMs = 0;
        return;
    }

    g_pendingRandomBotCount -= started;

    if (!g_pendingRandomBotCount)
    {
        LOG_INFO("module.coa-playerbots",
            "BotMgr: gradual spawn finished -- created {} of {} requested random bots ({} tanks, {} healers).",
            g_pendingRandomBotCreated, g_pendingRandomBotRequested, g_spawnRun.tanks, g_spawnRun.healers);
        g_spawnRun = BotSpawnRoleFloor::Counters{};
        g_pendingRandomBotCreated = 0;
        g_pendingRandomBotRequested = 0;
    }
}

namespace
{
// A fresh population bot's spec is rolled here, at clone time, instead of inherited: the clone copies
// the template's character_settings, which handed every bot of a class the template's spec -- every
// live Tinker bot was Invention, every Witch Hunter Black Knight -- so ChooseSpecForBot's role
// balancing never ran for a single one of them. Writing it before the first login also means
// mod-ascension-compat reads this spec on login rather than caching the template's.
uint32 RollSpecForClass(uint8 classId)
{
    float tankPct = sConfigMgr->GetOption<float>("CoaBots.SpecBalance.TankTargetPct", 20.0f);
    float healerPct = sConfigMgr->GetOption<float>("CoaBots.SpecBalance.HealerTargetPct", 20.0f);
    uint32 const minTanks = sConfigMgr->GetOption<uint32>("CoaBots.SpecBalance.MinTankCount", 10);
    uint32 const minHealers = sConfigMgr->GetOption<uint32>("CoaBots.SpecBalance.MinHealerCount", 10);

    // Inside a random run the floors win until they are met, so the finished run really contains the
    // configured tank/healer minimum; outside a run this stays the historical percentage roll.
    float roll = float(RandomInt(1, 100));
    BotSpawnRoleFloor::Role const rolled = roll <= tankPct ? BotSpawnRoleFloor::Role::Tank
        : roll <= tankPct + healerPct ? BotSpawnRoleFloor::Role::Healer
        : BotSpawnRoleFloor::Role::Dps;
    BotSpawnRoleFloor::Targets const targets = BotSpawnRoleFloor::ComputeTargets(
        g_spawnRun.total, tankPct, healerPct, minTanks, minHealers);
    BotSpawnRoleFloor::Role const picked = BotSpawnRoleFloor::PickRole(g_spawnRun, targets, rolled);

    BotRole wanted = picked == BotSpawnRoleFloor::Role::Tank ? BotRole::Tank
        : picked == BotSpawnRoleFloor::Role::Healer ? BotRole::Healer
        : BotRole::Dps;

    for (BotRole role : { wanted, BotRole::Dps, BotRole::Tank, BotRole::Healer })
    {
        std::vector<uint32> specs = BotAI::GetSpecsForRole(classId, role);
        if (!specs.empty())
        {
            uint32 const spec = specs[RandomInt(0, uint32(specs.size()) - 1)];
            // Count what the spec actually is: the lookup above falls back to another role when the
            // class has no build for the wanted one.
            BotRole const actual = BotAI::GetRoleForClassSpec(classId, spec);
            BotSpawnRoleFloor::NotePicked(g_spawnRun,
                actual == BotRole::Tank ? BotSpawnRoleFloor::Role::Tank
                : actual == BotRole::Healer ? BotSpawnRoleFloor::Role::Healer
                : BotSpawnRoleFloor::Role::Dps);
            return spec;
        }
    }
    return 0;
}

std::string Zeros(uint32 count)
{
    std::string zeros;
    for (uint32 i = 0; i < count; ++i)
        zeros += "0 ";
    return zeros;
}

// Everything on the cloned row that belongs to the level-80 template rather than to a character of
// this level. Level is the one that matters most: written here, the bot's first login already happens
// at its real level, so mod-ascension-compat's progression sync gives it that level's kit. The old
// flow logged in at 80 and only lowered the level afterwards with GiveLevel, which removes nothing --
// confirmed live: bots averaged 1318 spells at levels 1-10 against 1389 at 80. The masks are written
// as the exact number of zero tokens the loader expects (14 taxi, 128 explored-zone, 6 title words).
std::vector<std::pair<std::string, std::string>> FreshCharacterOverrides(uint8 level)
{
    uint32 money = uint32(level) * level * 20 * RandomInt(50, 150) / 100;
    return {
        { "level", std::to_string(level) },
        { "xp", "0" },
        { "money", std::to_string(money) },
        { "totaltime", "0" },
        { "leveltime", "0" },
        { "taximask", "'" + Zeros(14) + "'" },
        { "exploredZones", "'" + Zeros(128) + "'" },
        { "knownTitles", "'" + Zeros(6) + "'" },
        { "chosenTitle", "0" },
    };
}

// level 0 keeps the template's own row untouched (the original .botcmd spawnrandom / BG-fill
// behaviour: a level-80 copy); any other level creates a fresh character of that level.
// forcedClassId == 0 (the default) keeps the original random-pick behavior. A non-zero value
// requests that exact class instead of a random one from availableClasses -- and, unlike the
// random pick, fails loudly (returns 0, PSendSysMessage naming the class) rather than silently
// substituting a different class when no matching-faction template exists for it. Callers that
// need every class covered (SpawnClassFleet) need to know which ones are missing, not have gaps
// papered over.
ObjectGuid::LowType CreateBotClone(uint8 race, ChatHandler* handler, uint8 level, uint8 forcedClassId,
    uint32 forcedSpec, std::string const& requestedArchetype,
    BotCreationPolicy::Source source, bool inExplicitBatch)
{
    BotCreationPolicy::Decision const policy =
        BotCreationPolicy::Evaluate(source, handler != nullptr, inExplicitBatch, sBotMgr->BotsEnabled());
    if (!policy.allowed)
    {
        LOG_ERROR("module.coa-playerbots",
            "BotSpawn: blocked implicit bot character creation (source={}, reason={}, race={}, level={}).",
            BotCreationPolicy::SourceName(source), policy.reason, uint32(race), uint32(level));
        return 0;
    }

    uint8 const checkLevel = level ? level : uint8(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL));
    std::string validationError;
    if (!ValidateCustomSpawnParams(1, checkLevel, forcedClassId, forcedSpec, requestedArchetype, validationError))
    {
        LOG_ERROR("module.coa-playerbots", "BotMgr: rejected bot creation request: {}", validationError);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: rejected bot creation request: {}."), validationError);
        return 0;
    }

    auto const allowedRaces = GetValidBotRaces();
    if (std::find(allowedRaces.begin(), allowedRaces.end(), race) == allowedRaces.end())
        return 0;
    std::unordered_map<uint8, ClassTemplates> const& templateRoster = GetClassTemplateRoster();
    if (templateRoster.empty())
    {
        if (handler)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: no usable template characters found (need at least one level 80+ character "
                "per class, not on account 1)."));
        return 0;
    }
    if (CharacterColumns().empty())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: could not read the characters table schema, aborting."));
        return 0;
    }

    // A template of the requested race's own faction is preferred -- CloneCharacter copies a
    // template's map/position/homebind verbatim regardless of the new character's race, so cloning
    // an Orc from a Human template's row once put a Horde bot in the middle of Stormwind (confirmed
    // live). A fresh levelled bot (level != 0) is exempt when its class has no same-faction
    // template: ApplyFreshBotSetup force-relocates it to its own race's hub on first login, so the
    // template's position never matters. Without that exemption ten classes, whose templates are all
    // one faction, could never be played by the other.
    size_t wantedTeam = Player::TeamIdForRace(race) == TEAM_ALLIANCE ? 0 : 1;
    std::vector<uint8> availableClasses;
    std::unordered_set<uint8> excludedClasses = GetExcludedBotClasses();
    availableClasses.reserve(templateRoster.size());
    for (auto const& [classId, tmpl] : templateRoster)
        if (!excludedClasses.count(classId)
            && (tmpl.byTeam[wantedTeam].guid || (level && tmpl.byTeam[1 - wantedTeam].guid)))
            availableClasses.push_back(classId);

    if (availableClasses.empty())
    {
        if (handler)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: no template character of race {}'s faction found (need at least one "
                "level 80+ character of a matching-faction race, not on account 1)."), uint32(race));
        return 0;
    }

    // The client data also names races that have no starting data for a class: such a character is created and
    // then refused by the core at every login.
    availableClasses.erase(std::remove_if(availableClasses.begin(), availableClasses.end(),
        [race](uint8 candidate) { return !sObjectMgr->GetPlayerInfo(race, candidate); }), availableClasses.end());

    if (availableClasses.empty())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: race {} has no starting data for any available class -- skipped."),
                uint32(race));
        return 0;
    }

    if (forcedClassId && excludedClasses.count(forcedClassId))
    {
        if (handler)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: class {} is excluded from bot spawning by CoaBots.ExcludedBotClasses -- "
                "not spawned, not substituted."), uint32(forcedClassId));
        return 0;
    }

    uint8 classId;
    if (forcedClassId)
    {
        if (std::find(availableClasses.begin(), availableClasses.end(), forcedClassId) == availableClasses.end())
        {
            if (handler)
                handler->PSendSysMessage(
                    BotStrings::Tr("BotMgr: class {} has no level 80+ template character of race {}'s faction (not on account 1) "
                    "or race {} cannot be that class -- skipped, not substituted."), uint32(forcedClassId),
                    uint32(race), uint32(race));
            return 0;
        }
        classId = forcedClassId;
    }
    else
        classId = availableClasses[RandomInt(0, availableClasses.size() - 1)];

    std::string accountPrefix = sConfigMgr->GetOption<std::string>("CoaBots.RandomSpawn.AccountPrefix", "CoaBotHost");
    uint32 charactersPerAccount = sWorld->getIntConfig(CONFIG_CHARACTERS_PER_ACCOUNT);
    uint32 accountId = FindOrCreateBotAccount(accountPrefix, charactersPerAccount, handler, source, inExplicitBatch);
    if (!accountId)
        return 0;

    if (!sScriptMgr->CanAccountCreateCharacter(accountId, race, classId))
    {
        LOG_INFO("module.coa-playerbots", "BotMgr: creation of race {} class {} rejected by server policy",
            uint32(race), uint32(classId));
        return 0;
    }

    ClassTemplates const& templates = templateRoster.at(classId);
    uint32 templateGuid = templates.byTeam[wantedTeam].guid ? templates.byTeam[wantedTeam].guid
        : templates.byTeam[1 - wantedTeam].guid;
    uint8 gender = uint8(RandomInt(0, 1));
    std::string name = GenerateUniqueName(race, gender);
    if (name.empty())
    {
        LOG_ERROR("module.coa-playerbots", "BotSpawn: no valid unused name available for race {} gender {}", race, gender);
        return 0;
    }

    std::vector<std::pair<std::string, std::string>> overrides;
    if (level)
        overrides = FreshCharacterOverrides(level);

    ObjectGuid::LowType newGuid = CloneCharacter(templateGuid, accountId, name, race, gender, overrides);

    uint32 spec = 0;
    if (level)
    {
        // A Reborn bot's spec is chosen at its first login, against the bots already online, so that the tank and
        // healer shares hold (BotTalentBuilds::ChooseRebornSpec). 0 leaves that choice open.
        bool const chosenAtLogin = BotAI::GetServerRuleset() == BotAI::BotRuleset::Reborn;
        spec = forcedSpec ? forcedSpec : chosenAtLogin ? 0 : RollSpecForClass(classId);
        CharacterDatabase.DirectExecute(
            "REPLACE INTO character_settings (guid, source, data) VALUES ({}, 'core.ascension_active_spec', '{} ')",
            newGuid, spec);
        if (!requestedArchetype.empty())
        {
            uint32 specIdx = (spec > 0) ? (spec - 1) : 0;
            CharacterDatabasePreparedStatement* activeStmt = CharacterDatabase.GetPreparedStatement(CHAR_REP_COA_BUILD_CREATOR_ACTIVE);
            activeStmt->SetData(0, newGuid);
            activeStmt->SetData(1, uint8(specIdx));
            activeStmt->SetData(2, requestedArchetype);
            activeStmt->SetData(3, 1);
            activeStmt->SetData(4, 0);
            CharacterDatabase.Execute(activeStmt);
        }
    }

    if (classId == 10)
    {
        CharacterDatabase.DirectExecute(
            "REPLACE INTO coa_character_gamemode (guid, gameMode) VALUES ({}, 64)",
            newGuid);
    }

    uint8 cachedLevel = level ? level : 80;
    sCharacterCache->AddCharacterCacheEntry(ObjectGuid::Create<HighGuid::Player>(newGuid), accountId,
        name, gender, race, classId, cachedLevel);

    LOG_INFO("module.coa-playerbots",
        "BotMgr: created random bot '{}' (guid {}, class {}, race {}, level {}, spec {}, account {}).",
        name, newGuid, classId, race, cachedLevel, spec, accountId);
    return newGuid;
}
}

ObjectGuid::LowType CreateOneRandomBot(uint8 race, ChatHandler* handler, BotCreationPolicy::Source source)
{
    return CreateBotClone(race, handler, 0, 0, 0, "", source, false);
}

ObjectGuid::LowType CreateClassBot(uint8 classId, uint8 race, uint8 level, ChatHandler* handler,
    BotCreationPolicy::Source source)
{
    return CreateBotClone(race, handler, level, classId, 0, "", source, false);
}

void SpawnClassFleet(uint8 race, uint8 level, ChatHandler* handler)
{
    if (!sBotMgr->BotsEnabled())
    {
        if (handler)
            handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
        return;
    }

    BotAI::BotDebugLog::Clear();
    GetClassTemplateRoster(true, true);

    BotAI::BotRuleset ruleset = BotAI::GetServerRuleset();
    std::vector<uint8> classesToSpawn;
    if (ruleset == BotAI::BotRuleset::Reborn)
    {
        classesToSpawn = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 11 };
    }
    else if (ruleset == BotAI::BotRuleset::Wildcard)
    {
        classesToSpawn = { 10, 10, 10, 10, 10 };
    }
    else
    {
        std::unordered_set<uint8> excludedClasses = GetExcludedBotClasses();
        for (uint8 c = 12; c <= 32; ++c)
            if (!excludedClasses.count(c))
                classesToSpawn.push_back(c);
    }

    uint32 created = 0;
    std::vector<uint8> failedClasses;
    for (size_t i = 0; i < classesToSpawn.size(); ++i)
    {
        uint8 classId = classesToSpawn[i];
        ObjectGuid::LowType newGuid = CreateClassBot(classId, race, level, handler,
            BotCreationPolicy::Source::ExplicitAdminCommand);
        if (!newGuid)
        {
            failedClasses.push_back(classId);
            continue;
        }

        uint8 slot = uint8(created + 1);
        BotAI::BotDebugLog::Register(ObjectGuid::Create<HighGuid::Player>(newGuid), slot);

        ++created;
        sBotMgr->SpawnBot(newGuid, handler, [level, ruleset, i](Player* bot) {
            if (ruleset == BotAI::BotRuleset::Wildcard)
            {
                // Assign archetypes 1..5 for Wildcard fleet bots
                uint32 archetypeSpec = uint32((i % 5) + 1);
                bot->UpdatePlayerSetting("core.ascension_active_spec", 0, archetypeSpec);
                CharacterDatabase.DirectExecute(
                    "REPLACE INTO character_settings (guid, source, data) VALUES ({}, 'core.ascension_active_spec', '{} ')",
                    bot->GetGUID().GetCounter(), archetypeSpec);
            }
            ApplyFreshBotSetup(bot, level);
        });
    }

    if (handler)
    {
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: spawnfleet created {} of {} class bots (race {}, level {})."),
            created, uint32(classesToSpawn.size()), uint32(race), uint32(level));
        if (!failedClasses.empty())
        {
            std::string missing;
            for (uint8 classId : failedClasses)
                missing += (missing.empty() ? "" : ", ") + std::to_string(uint32(classId));
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: spawnfleet -- no matching-faction template for class id(s): {}."), missing);
        }
    }
    LOG_INFO("module.coa-playerbots", "BotMgr: spawnfleet created {} of {} class bots (race {}, level {}, {} missing).",
        created, classesToSpawn.size(), race, level, failedClasses.size());
}

void SpawnCustomBots(uint32 count, uint8 level, uint8 forcedClassId, uint32 forcedSpec, std::string const& requestedArchetype, ChatHandler* handler)
{
    if (!sBotMgr->BotsEnabled())
    {
        if (handler)
            handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
        return;
    }

    std::string validationError;
    if (!ValidateCustomSpawnParams(count, level, forcedClassId, forcedSpec, requestedArchetype, validationError))
    {
        LOG_ERROR("module.coa-playerbots", "BotMgr: spawncustom rejected: {}", validationError);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: spawncustom rejected: {}."), validationError);
        return;
    }

    GetClassTemplateRoster(true, true);
    uint32 created = 0;
    for (uint32 i = 0; i < count; ++i)
    {
        uint8 race = (i % 2 == 1) ? 2 : 1;
        ObjectGuid::LowType newGuid = CreateBotClone(race, handler, level, forcedClassId, forcedSpec,
            requestedArchetype, BotCreationPolicy::Source::ExplicitAdminCommand, false);
        if (!newGuid)
            continue;

        ++created;
        sBotMgr->SpawnBot(newGuid, handler, [level, forcedSpec, requestedArchetype](Player* bot) {
            ApplyFreshBotSetup(bot, level, forcedSpec, requestedArchetype);
        });
    }

    if (handler)
    {
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: spawncustom created and spawned {} of {} bots (level {}, class {}, spec {})."),
            created, count, uint32(level), uint32(forcedClassId), forcedSpec);
    }
}

namespace
{
// Every primary profession (11), the 3 uncapped secondaries, and this realm's own two custom
// ones -- confirmed live: unlike stock WotLK's 2-primary-profession cap, CoA lets one character
// hold every profession at once, so a fresh population bot just gets all of them instead of a
// random subset.
constexpr uint32 PROFESSION_SKILLS[] = {
    171, 164, 333, 202, 165, 197, 182, 186, 393, 755, 773, // Alchemy, Blacksmithing, Enchanting,
                                                            // Engineering, Leatherworking, Tailoring,
                                                            // Herbalism, Mining, Skinning, Jewelcrafting, Inscription
    185, 129, 356,                                         // Cooking, First Aid, Fishing
    732, 757,                                               // Woodcutting, Woodworking (CoA custom)
};

constexpr uint32 BAG_ITEM_ID = 54443;  // "Embersilk Bag" -- 22 slots, not soulbound, no class/level restriction (the largest plain bag)

// Candidate pool for one (class, subclass, InventoryType) combination, cached after its first
// query -- see CandidatePool's comment for why. {requiredLevel, itemLevel, entry, quality}.
struct LevelItemCandidate
{
    uint32 requiredLevel;
    uint32 itemLevel;
    uint32 entry;
    uint32 quality;
};

// Index the already-loaded item templates once; repairing a bot never scans the item SQL table.
// Both views are built in the same pass, regardless of who calls first: a class-agnostic pool
// (anyClass=true, used from the level cap where the tier pieces are class restricted and
// BotGear::Allowed's CanUseItem picks the class out later) and a class-free pool (anyClass=false,
// used while levelling, which keeps only items every class may wear). Building only the caller's
// view left the other view's keys missing for the rest of the process: a level-1 bot repaired first
// at startup made every level-60 pool come back empty (no candidate, rejected item checks: none).
std::vector<LevelItemCandidate> const& CandidatePool(uint32 itemClass, uint32 subclass, uint32 inventoryType,
    bool anyClass = false)
{
    static std::unordered_map<uint64, std::vector<LevelItemCandidate>> unrestrictedCache;
    static std::unordered_map<uint64, std::vector<LevelItemCandidate>> classFreeCache;
    static std::vector<LevelItemCandidate> const emptyPool;
    static bool loaded = false;
    if (!loaded)
    {
        loaded = true;
        for (auto const& [entry, item] : *sObjectMgr->GetItemTemplateStore())
        {
            if ((item.Class != ITEM_CLASS_WEAPON && item.Class != ITEM_CLASS_ARMOR) ||
                item.Quality < ITEM_QUALITY_NORMAL || item.Quality > ITEM_QUALITY_EPIC ||
                item.RequiredSkill || item.RequiredSpell ||
                item.RequiredHonorRank || item.RequiredCityRank || item.RequiredReputationFaction ||
                item.Map || item.Area || item.HolidayId ||
                (item.AllowableRace != uint32(-1) && (item.AllowableRace & 1791) != 1791))
                continue;
            uint64 key = (uint64(item.Class) << 40) | (uint64(item.SubClass) << 24) | item.InventoryType;
            LevelItemCandidate candidate{ item.RequiredLevel, item.ItemLevel, entry, item.Quality };
            unrestrictedCache[key].push_back(candidate);
            if (item.AllowableClass == uint32(-1))
                classFreeCache[key].push_back(candidate);
        }
    }
    uint64 key = (uint64(itemClass) << 40) | (uint64(subclass) << 24) | inventoryType;
    auto const& cache = anyClass ? unrestrictedCache : classFreeCache;
    auto found = cache.find(key);
    return found == cache.end() ? emptyPool : found->second;
}

// Highest quality one gear slot may roll for a bot of this level: mostly greens while levelling,
// blues toward the cap, the occasional epic at 80. Rolled per slot, so a bot ends up with a mix
// the way a real character does instead of a uniform set.
uint32 RollQualityCap(uint8 level)
{
    uint32 roll = RandomInt(1, 100);
    if (level <= 20)
        return roll <= 25 ? ITEM_QUALITY_NORMAL : roll <= 90 ? ITEM_QUALITY_UNCOMMON : ITEM_QUALITY_RARE;
    if (level <= 60)
        return roll <= 5 ? ITEM_QUALITY_NORMAL : roll <= 75 ? ITEM_QUALITY_UNCOMMON : ITEM_QUALITY_RARE;
    if (level < 80)
        return roll <= 55 ? ITEM_QUALITY_UNCOMMON : ITEM_QUALITY_RARE;
    return roll <= 20 ? ITEM_QUALITY_UNCOMMON : roll <= 90 ? ITEM_QUALITY_RARE : ITEM_QUALITY_EPIC;
}

// At the level cap every bot is geared to tier-one epics (see GearUpSixtyBotForTierOne), so the
// quality is fixed there instead of rolled per slot; below it the per-slot roll still applies.
uint32 GearQualityCap(uint8 level)
{
    return level >= BotGearPolicy::HeirloomLevelCap ? BotGearPolicy::TierOneQuality : RollQualityCap(level);
}

// Candidates from the last few levels, so a bot looks like it levelled into its gear rather than
// being handed the best item its level can wear. Falls back to anything wearable when that window is
// empty for a slot, which happens at the lowest levels and for rarer item types -- that fallback is
// what keeps a slot fillable at all, and the ranking below only orders what the gate accepted. Every
// candidate here is wearer-legal (BotGear::RejectReason): item level is NOT a filter, only the
// ordering, so a piece far above the target still fills a slot that has nothing nearer.
std::vector<uint32> GearPool(Player* bot, uint32 itemClass, uint32 subclass, uint32 inventoryType, uint8 level,
    uint32 qualityCap, size_t maxCount = 64)
{
    CoaBotPerf::Scope scope(CoaBotPerf::Metric::GearPool);
    // At the cap the tier-one pieces are class restricted, and this generic pool drops every
    // class-restricted item, so the cap pool is the unfiltered one and BotGear::Allowed's CanUseItem
    // check picks the class out afterwards.
    bool const anyClass = level >= BotGearPolicy::HeirloomLevelCap;
    std::vector<LevelItemCandidate> matches;
    std::map<std::string, uint64> rejects;
    for (uint32 window : { 5u, 255u })
    {
        for (LevelItemCandidate const& candidate : CandidatePool(itemClass, subclass, inventoryType, anyClass))
        {
            if (candidate.requiredLevel > level || candidate.requiredLevel + window < level ||
                candidate.quality > qualityCap)
                continue;
            char const* reason = BotGear::RejectReason(bot, sObjectMgr->GetItemTemplate(candidate.entry));
            if (!reason)
                matches.push_back(candidate);
            else
                ++rejects[reason];
        }
        if (!matches.empty())
            break;
    }
    // The empty-slot warning is only honest when the pool really had nothing wearable; a slot that
    // had candidates but no piece near the target is not an empty-slot case.
    if (BotGearPolicy::WarnEmptySlot(!matches.empty()))
        BotGear::NoteEmptyPool(bot, itemClass, subclass, inventoryType, level, rejects);

    // Ranked for BOTH halves of the pick: the closest pieces come first for the maxCount cut (rings,
    // trinkets and weapons only offer a handful), and TryEquipBestOf applies the same rule against the
    // piece already worn. Distance from the target comes first, the old role/power ordering second.
    float const target = BotGear::ItemLevelTarget(bot);
    std::sort(matches.begin(), matches.end(), [bot, level, target](LevelItemCandidate const& a, LevelItemCandidate const& b)
    {
        float const aDistance = BotGearPolicy::TargetDistance(
            sObjectMgr->GetItemTemplate(a.entry)->GetItemLevelIncludingQuality(level), target);
        float const bDistance = BotGearPolicy::TargetDistance(
            sObjectMgr->GetItemTemplate(b.entry)->GetItemLevelIncludingQuality(level), target);
        if (aDistance != bDistance)
            return aDistance < bDistance;
        float aPower = BotGear::PowerScore(bot, sObjectMgr->GetItemTemplate(a.entry));
        float bPower = BotGear::PowerScore(bot, sObjectMgr->GetItemTemplate(b.entry));
        if (aPower != bPower)
            return aPower > bPower;
        if (a.quality != b.quality)
            return a.quality > b.quality;
        if (a.requiredLevel != b.requiredLevel)
            return a.requiredLevel > b.requiredLevel;
        return a.itemLevel > b.itemLevel;
    });

    std::vector<uint32> pool;
    for (size_t i = 0; i < matches.size() && i < maxCount; ++i)
        pool.push_back(matches[i].entry);
    return pool;
}

// Same "check CanEquipNewItem before ever touching what's already there" shape as
// BotMgr::GearUpBot -- see its header comment for why the order matters (a candidate this bot's
// class/spec genuinely can't use must never cost it whatever it already had equipped).
bool repairingGear = false;

// Set for the duration of a pass that may only close empty slots (GearUpFreshBotForLevel's levelling
// branch): TryEquipBestOf reads it, so every call site of the slot plan honours "keep what is already
// worn" without threading the flag through all of them.
bool fillingEmptySlots = false;

// One "gear-over-target" line per bot per re-dress. A piece 15 or more item levels above the outfit
// target is legal (nothing may be refused for its item level), but it is the case where the pool had
// nothing nearer and the bot ends up stronger than the player it follows -- worth one log line, not
// one per slot. The set holds the bots already reported in the current pass; GearPassScope clears it
// when the outermost pass starts, so nested passes (group dressing calls the fill pass up to three
// times) still write one line per re-dress.
std::unordered_set<uint64> overTargetNoted;
unsigned gearPassDepth = 0;

struct GearPassScope
{
    GearPassScope()
    {
        if (gearPassDepth++ == 0)
            overTargetNoted.clear();
    }
    ~GearPassScope() { --gearPassDepth; }
};

// Uppercase slot token for that line ("HANDS"), so an operator can grep the log per slot. The human
// slot names the heirloom report writes are deliberately separate from it.
char const* GearSlotToken(uint8 slot)
{
    switch (slot)
    {
        case EQUIPMENT_SLOT_HEAD: return "HEAD";
        case EQUIPMENT_SLOT_NECK: return "NECK";
        case EQUIPMENT_SLOT_SHOULDERS: return "SHOULDER";
        case EQUIPMENT_SLOT_BODY: return "BODY";
        case EQUIPMENT_SLOT_CHEST: return "CHEST";
        case EQUIPMENT_SLOT_WAIST: return "WAIST";
        case EQUIPMENT_SLOT_LEGS: return "LEGS";
        case EQUIPMENT_SLOT_FEET: return "FEET";
        case EQUIPMENT_SLOT_WRISTS: return "WRIST";
        case EQUIPMENT_SLOT_HANDS: return "HANDS";
        case EQUIPMENT_SLOT_FINGER1: return "FINGER1";
        case EQUIPMENT_SLOT_FINGER2: return "FINGER2";
        case EQUIPMENT_SLOT_TRINKET1: return "TRINKET1";
        case EQUIPMENT_SLOT_TRINKET2: return "TRINKET2";
        case EQUIPMENT_SLOT_BACK: return "BACK";
        case EQUIPMENT_SLOT_MAINHAND: return "MAINHAND";
        case EQUIPMENT_SLOT_OFFHAND: return "OFFHAND";
        case EQUIPMENT_SLOT_RANGED: return "RANGED";
        case EQUIPMENT_SLOT_TABARD: return "TABARD";
        default: return "SLOT";
    }
}

// The report itself, written only when the piece just equipped sits OverTargetReportDelta or more
// above the target the pass aimed at, and at most once per bot per pass.
void NoteOverTargetGear(Player* bot, uint8 slot, uint32 entry, float adjustedItemLevel, float target)
{
    if (!bot || !BotGearPolicy::OverTarget(adjustedItemLevel, target))
        return;
    if (!overTargetNoted.insert(bot->GetGUID().GetCounter()).second)
        return;
    LOG_WARN("module.coa-playerbots.gear", "gear-over-target bot '{}' slot {} item {} ilvl {} vs target {} delta +{}",
        bot->GetName(), GearSlotToken(slot), entry, uint32(adjustedItemLevel + 0.5f), uint32(target + 0.5f),
        uint32(adjustedItemLevel - target + 0.5f));
}

// Below the heirloom cap an acceptable piece is an heirloom wherever one exists for the slot, and a
// level-appropriate normal piece only where none does (BotGear::Allowed decides which of the two a
// slot is in), so the existing-piece check and the candidate filter always agree.
bool AcceptablePiece(Player* bot, ItemTemplate const* item, bool heirloomOnly)
{
    return heirloomOnly ? BotGear::AllowedHeirloom(bot, item) : BotGear::Allowed(bot, item);
}

// Pick and equip the piece one slot should end up with. "Best" is the candidate nearest the outfit
// target (BotGear::ItemLevelTarget) that is not a trade down from what the slot already wears: item
// level orders the choice, the role/power score breaks a tie, and an empty slot takes any wearable
// piece at all. Those three rules are the fill-first outfit -- a piece far above the target is worn
// when the pool has nothing nearer, and a stronger outfit is never traded down for a nearer target.
bool TryEquipBestOf(Player* bot, uint8 slot, std::vector<uint32> const& candidates, uint8 level, bool heirloomOnly = false)
{
    CoaBotPerf::Scope scope(CoaBotPerf::Metric::GearEquip);
    if (fillingEmptySlots && bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
        return false;
    if (repairingGear)
        if (Item* existing = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            if (AcceptablePiece(bot, existing->GetTemplate(), heirloomOnly) || BotAI::IsProfessionTool(existing->GetTemplate()))
                return false;
    uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    BotRole role = BotAI::GetRoleForClassSpec(bot->getClass(), activeSpec);

    float const target = BotGear::ItemLevelTarget(bot);

    uint32 bestItem = 0;
    float bestScore = -1.0f;
    // -1 means "nothing chosen yet": PreferredPiece then takes the first wearable candidate, and
    // OutfitUpgrade lets it do so however far above the target the piece sits.
    float bestAdjusted = -1.0f;
    float wornAdjusted = -1.0f;

    if (Item* existing = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
    {
        if (ItemTemplate const* existingTmpl = existing->GetTemplate(); AcceptablePiece(bot, existingTmpl, heirloomOnly))
        {
            bestScore = BotAI::ScoreItemForBot(bot, existingTmpl, role) + BotGear::PowerScore(bot, existingTmpl);
            bestAdjusted = existingTmpl->GetItemLevelIncludingQuality(level);
            wornAdjusted = bestAdjusted;
        }
    }

    // Small, deterministic per-(bot, slot, item) jitter -- purely to stop every bot of the same
    // class/level/role from equipping the literal same item id when several candidates score
    // within noise of each other (now that GearPool offers more than one).
    // Seeded from stable identifiers (not rand()) so the same bot always resolves the same way
    // between gearing passes rather than re-rolling its look on every geartrainer run. Kept small
    // relative to ScoreItemForBot's typical spread (single stat points already swing the score by
    // several points) so it only breaks near-ties, never overrides a genuinely better item.
    auto jitter = [&](uint32 itemId) -> float
    {
        uint32 h = bot->GetGUID().GetCounter() * 2654435761u + slot * 40503u + itemId * 2246822519u;
        return float(h % 500) / 100.0f; // 0.0 - 5.0
    };

    uint32 rejAccept = 0;
    uint32 rejPref = 0;
    uint32 rejEquip = 0;
    uint32 rejKit = 0;
    uint32 rejDown = 0;
    for (uint32 itemId : candidates)
    {
        if (!itemId)
            continue;
        ItemTemplate const* tmpl = sObjectMgr->GetItemTemplate(itemId);
        if (!AcceptablePiece(bot, tmpl, heirloomOnly))
        {
            ++rejAccept;
            continue;
        }
        if (!sBotMgr->MatchesGearPreferenceOnly(bot, itemId))
        {
            ++rejPref;
            continue;
        }
        // The weapon has to be one the learned kit can use (a two-hander has no place in a spec that
        // wants a shield). Armor is already limited by CanUseItem below.
        if ((slot == EQUIPMENT_SLOT_MAINHAND || slot == EQUIPMENT_SLOT_RANGED) && tmpl->Class == ITEM_CLASS_WEAPON &&
            !BotAI::WeaponSatisfiesKit(bot, tmpl, slot))
        {
            ++rejKit;
            continue;
        }

        if (tmpl->Class != ITEM_CLASS_ARMOR)
        {
            uint16 dest = uint16(slot) | (uint16(INVENTORY_SLOT_BAG_0) << 8);
            if (bot->CanEquipNewItem(NULL_SLOT, dest, itemId, true) != EQUIP_ERR_OK)
            {
                ++rejEquip;
                continue;
            }
        }
        else if (bot->CanUseItem(tmpl) != EQUIP_ERR_OK || !Player::IsEquipmentPos(INVENTORY_SLOT_BAG_0, slot))
        {
            ++rejEquip;
            continue;
        }

        float const adjusted = tmpl->GetItemLevelIncludingQuality(level);
        if (!BotGearPolicy::OutfitUpgrade(adjusted, wornAdjusted))
        {
            ++rejDown;
            continue;
        }
        float const score = BotAI::ScoreItemForBot(bot, tmpl, role) + BotGear::PowerScore(bot, tmpl) + jitter(itemId);
        if (BotGearPolicy::PreferredPiece(adjusted, score, bestAdjusted, bestScore, target))
        {
            bestAdjusted = adjusted;
            bestScore = score;
            bestItem = itemId;
        }
    }

    if (slot <= EQUIPMENT_SLOT_HANDS && !bestItem)
        LOG_DEBUG("module.coa-playerbots.gear",
            "T1 reject slot {} candidates {} accept {} pref {} equip {} kit {} downgrade {} best 0",
            uint32(slot), candidates.size(), rejAccept, rejPref, rejEquip, rejKit, rejDown);

    if (bestItem)
    {
        if (Item* existing = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
        {
            if (BotAI::IsProfessionTool(existing->GetTemplate()))
            {
                if (!BotAI::MoveEquippedToolToBags(bot, slot))
                    return false;
            }
            else if (!BotGear::PreserveSlot(bot, slot))
                return false;
        }
        if (ItemTemplate const* chosen = sObjectMgr->GetItemTemplate(bestItem))
            BotGear::EnsureProficiency(bot, chosen);

        if (!bot->StoreNewItemInBestSlots(bestItem, 1))
            return false;
        NoteOverTargetGear(bot, slot, bestItem, bestAdjusted, target);
        return true;
    }
    return false;
}

// Heirloom gear for bots below the level cap: one query fills an inventory-type -> entries map and
// every candidate below comes from it, so a levelling bot never rolls a normal item. A slot with no
// heirloom of the right type in item_template simply stays empty -- BotGear::Allowed refuses
// everything else there, which is what stops a quiet fallback to greens.
std::unordered_map<uint32, std::vector<uint32>> const& HeirloomCatalogue()
{
    static std::unordered_map<uint32, std::vector<uint32>> catalogue;
    static bool loaded = false;
    if (loaded)
        return catalogue;
    loaded = true;

    QueryResult result = WorldDatabase.Query(
        "SELECT entry, InventoryType FROM item_template WHERE Quality = {} AND class IN ({}, {}) ORDER BY InventoryType, entry",
        uint32(ITEM_QUALITY_HEIRLOOM), uint32(ITEM_CLASS_WEAPON), uint32(ITEM_CLASS_ARMOR));
    uint32 entries = 0;
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            catalogue[fields[1].Get<uint32>()].push_back(fields[0].Get<uint32>());
            ++entries;
        } while (result->NextRow());
    }
    LOG_INFO("module.coa-playerbots.gear",
        "Heirloom gear: {} heirloom item(s) across {} equipment slot type(s) for bots below level {}.",
        entries, uint32(catalogue.size()), uint32(BotGearPolicy::HeirloomLevelCap));
    return catalogue;
}

std::vector<uint32> HeirloomPool(Player* bot, uint32 const* inventoryTypes, size_t count)
{
    CoaBotPerf::Scope scope(CoaBotPerf::Metric::GearPool);
    auto const& catalogue = HeirloomCatalogue();
    std::vector<uint32> pool;
    for (size_t i = 0; i < count; ++i)
    {
        auto const it = catalogue.find(inventoryTypes[i]);
        if (it == catalogue.end())
            continue;
        for (uint32 entry : it->second)
            if (ItemTemplate const* tmpl = sObjectMgr->GetItemTemplate(entry); tmpl && BotGear::AllowedHeirloom(bot, tmpl))
                pool.push_back(entry);
    }
    std::sort(pool.begin(), pool.end());
    pool.erase(std::unique(pool.begin(), pool.end()), pool.end());
    return pool;
}

// One line per bot per ten-level band when a slot has no heirloom at all: a levelling bot can be
// missing the same slots for its whole life, and a per-pass line would read like a ticker.
std::unordered_map<uint32, uint32> s_heirloomSlotNotes;

void NoteEmptyHeirloomSlots(Player* bot, std::string const& slots)
{
    if (slots.empty())
        return;
    uint32 const band = uint32(bot->GetLevel()) / 10;
    uint32 const guid = bot->GetGUID().GetCounter();
    auto const it = s_heirloomSlotNotes.find(guid);
    if (it != s_heirloomSlotNotes.end() && it->second == band)
        return;
    s_heirloomSlotNotes[guid] = band;
    LOG_INFO("module.coa-playerbots.gear",
        "Heirloom gear: '{}' (class {}, level {}) has no heirloom for slot(s) {}; those stay empty.",
        bot->GetName(), uint32(bot->getClass()), uint32(bot->GetLevel()), slots);
}

// A kit can demand a weapon subclass no heirloom offers (Headhunting before the thrown heirlooms,
// a caster's off-hand-only family). Saying so once per band keeps the gear repair line from reading
// like a tick when there is nothing wrong with the bot that any item could fix.
std::unordered_map<uint32, uint32> s_heirloomKitNotes;

void NoteHeirloomKitGap(Player* bot)
{
    uint32 const band = uint32(bot->GetLevel()) / 10;
    uint32 const guid = bot->GetGUID().GetCounter();
    auto const it = s_heirloomKitNotes.find(guid);
    if (it != s_heirloomKitNotes.end() && it->second == band)
        return;
    s_heirloomKitNotes[guid] = band;
    LOG_INFO("module.coa-playerbots.gear",
        "Heirloom gear: '{}' (class {}, level {}) needs a weapon subclass no heirloom covers; that slot stays empty.",
        bot->GetName(), uint32(bot->getClass()), uint32(bot->GetLevel()));
}

// Heirloom gear-up: the slot plan of GearUpFreshBotForLevel, but every candidate is an heirloom. The
// two ring and two trinket slots draw from disjoint halves of their pool so a bot never needs the
// same heirloom twice; a lone heirloom therefore fills one slot and leaves the other empty.
void GearUpWithHeirlooms(Player* bot, uint8 level)
{
    struct SlotPlan
    {
        uint8 slot;
        uint32 inventoryTypes[4];
    };
    static SlotPlan const plans[] = {
        { EQUIPMENT_SLOT_HEAD, { INVTYPE_HEAD } },
        { EQUIPMENT_SLOT_SHOULDERS, { INVTYPE_SHOULDERS } },
        { EQUIPMENT_SLOT_CHEST, { INVTYPE_CHEST, INVTYPE_ROBE } },
        { EQUIPMENT_SLOT_WAIST, { INVTYPE_WAIST } },
        { EQUIPMENT_SLOT_LEGS, { INVTYPE_LEGS } },
        { EQUIPMENT_SLOT_FEET, { INVTYPE_FEET } },
        { EQUIPMENT_SLOT_WRISTS, { INVTYPE_WRISTS } },
        { EQUIPMENT_SLOT_HANDS, { INVTYPE_HANDS } },
        { EQUIPMENT_SLOT_BACK, { INVTYPE_CLOAK } },
        { EQUIPMENT_SLOT_NECK, { INVTYPE_NECK } },
        { EQUIPMENT_SLOT_MAINHAND, { INVTYPE_2HWEAPON, INVTYPE_WEAPON, INVTYPE_WEAPONMAINHAND } },
        { EQUIPMENT_SLOT_OFFHAND, { INVTYPE_SHIELD, INVTYPE_HOLDABLE, INVTYPE_WEAPONOFFHAND } },
        // THROWN is a separate inventory type from RANGED/RANGEDRIGHT (Headhunting barbarians throw
        // axes), so a ranged demand can only be met by listing it here.
        { EQUIPMENT_SLOT_RANGED, { INVTYPE_RANGED, INVTYPE_RANGEDRIGHT, INVTYPE_THROWN, INVTYPE_RELIC } },
    };

    auto slotName = [](uint8 slot) -> std::string
    {
        switch (slot)
        {
            case EQUIPMENT_SLOT_HEAD: return "head";
            case EQUIPMENT_SLOT_SHOULDERS: return "shoulders";
            case EQUIPMENT_SLOT_CHEST: return "chest";
            case EQUIPMENT_SLOT_WAIST: return "waist";
            case EQUIPMENT_SLOT_LEGS: return "legs";
            case EQUIPMENT_SLOT_FEET: return "feet";
            case EQUIPMENT_SLOT_WRISTS: return "wrists";
            case EQUIPMENT_SLOT_HANDS: return "hands";
            case EQUIPMENT_SLOT_BACK: return "back";
            case EQUIPMENT_SLOT_NECK: return "neck";
            case EQUIPMENT_SLOT_MAINHAND: return "main hand";
            case EQUIPMENT_SLOT_OFFHAND: return "off hand";
            case EQUIPMENT_SLOT_RANGED: return "ranged";
            case EQUIPMENT_SLOT_FINGER1: return "finger 1";
            case EQUIPMENT_SLOT_FINGER2: return "finger 2";
            case EQUIPMENT_SLOT_TRINKET1: return "trinket 1";
            case EQUIPMENT_SLOT_TRINKET2: return "trinket 2";
            default: return Acore::StringFormat("slot {}", uint32(slot));
        }
    };

    std::string emptySlots;
    auto noteEmpty = [&emptySlots, &slotName](uint8 slot)
    {
        if (!emptySlots.empty())
            emptySlots += ", ";
        emptySlots += slotName(slot);
    };

    for (SlotPlan const& plan : plans)
    {
        // A two-hander leaves no room for an off hand; the engine would refuse the piece anyway.
        if (plan.slot == EQUIPMENT_SLOT_OFFHAND)
        {
            if (Item* mainHand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
                mainHand && mainHand->GetTemplate()->InventoryType == INVTYPE_2HWEAPON)
                continue;
        }
        size_t typeCount = 0;
        while (typeCount < 4 && plan.inventoryTypes[typeCount])
            ++typeCount;
        std::vector<uint32> candidates = HeirloomPool(bot, plan.inventoryTypes, typeCount);
        if (candidates.empty())
        {
            noteEmpty(plan.slot);
            continue;
        }
        if (plan.slot == EQUIPMENT_SLOT_MAINHAND || plan.slot == EQUIPMENT_SLOT_OFFHAND ||
            plan.slot == EQUIPMENT_SLOT_RANGED)
        {
            // Prefer a weapon the learned kit can actually use (BotAI::WeaponSatisfiesKit): a better
            // scored heirloom of the wrong subclass leaves the core spells uncastable, so a narrower
            // pool beats a higher number. Falls back to the whole pool rather than emptying the slot.
            std::vector<uint32> fitting;
            for (uint32 entry : candidates)
                if (BotAI::WeaponSatisfiesKit(bot, sObjectMgr->GetItemTemplate(entry), plan.slot))
                    fitting.push_back(entry);
            if (!fitting.empty())
                candidates.swap(fitting);
        }
        TryEquipBestOf(bot, plan.slot, candidates, level, true);
    }

    auto fillPair = [bot, level](uint8 first, uint8 second, std::vector<uint32> const& pool)
    {
        if (pool.empty())
            return false;
        std::vector<uint32> a, b;
        for (size_t i = 0; i < pool.size(); ++i)
            (i % 2 == 0 ? a : b).push_back(pool[i]);
        TryEquipBestOf(bot, first, a, level, true);
        if (!b.empty())
            TryEquipBestOf(bot, second, b, level, true);
        return true;
    };

    static uint32 const fingerTypes[] = { INVTYPE_FINGER };
    static uint32 const trinketTypes[] = { INVTYPE_TRINKET };
    if (!fillPair(EQUIPMENT_SLOT_FINGER1, EQUIPMENT_SLOT_FINGER2, HeirloomPool(bot, fingerTypes, 1)))
    {
        noteEmpty(EQUIPMENT_SLOT_FINGER1);
        noteEmpty(EQUIPMENT_SLOT_FINGER2);
    }
    if (!fillPair(EQUIPMENT_SLOT_TRINKET1, EQUIPMENT_SLOT_TRINKET2, HeirloomPool(bot, trinketTypes, 1)))
    {
        noteEmpty(EQUIPMENT_SLOT_TRINKET1);
        noteEmpty(EQUIPMENT_SLOT_TRINKET2);
    }

    NoteEmptyHeirloomSlots(bot, emptySlots);
    if (BotAI::KitGearMismatch(bot))
        NoteHeirloomKitGap(bot);
}

// The normal-gear slot plan: same 15-slot coverage and "try every armor type, first that's actually
// equippable wins" shape as BotMgr::GearUpBot (see its header comment: getClass() returns this
// realm's own custom ClassId, not a stock 1-11 value, so armor proficiency can't be inferred from
// class and has to be discovered by asking the real engine). Each slot rolls its own quality cap and
// draws from the last few levels' items (see GearPool), so bots look levelled rather than uniformly
// best-in-slot. Used at and above the heirloom cap, and below it only to close slots no heirloom
// covers (see the fillingEmptySlots flag).
void GearUpNormalSlots(Player* bot, uint8 level)
{
    static uint8 const armorSlots[8] = {
        EQUIPMENT_SLOT_HEAD, EQUIPMENT_SLOT_SHOULDERS, EQUIPMENT_SLOT_CHEST, EQUIPMENT_SLOT_WAIST,
        EQUIPMENT_SLOT_LEGS, EQUIPMENT_SLOT_FEET, EQUIPMENT_SLOT_WRISTS, EQUIPMENT_SLOT_HANDS,
    };
    static uint32 const armorInventoryTypes[8] = { 1, 3, 5, 6, 7, 8, 9, 10 };
    static uint8 const armorSubclasses[4] = { 4, 3, 2, 1 }; // plate, mail, leather, cloth

    bool const tierOne = level >= BotGearPolicy::HeirloomLevelCap;
    for (int i = 0; i < 8; ++i)
    {
        uint32 cap = GearQualityCap(level);
        std::vector<uint32> candidates;
        for (uint8 subclass : armorSubclasses)
        {
            std::vector<uint32> pool;
            for (uint32 item : GearPool(bot, 4, subclass, armorInventoryTypes[i], level, cap))
                pool.push_back(item);
            if (armorInventoryTypes[i] == 5) // chest: cloth robes use InventoryType=20, not 5
                for (uint32 robe : GearPool(bot, 4, subclass, 20, level, cap))
                    pool.push_back(robe);
            // At the cap the piece comes from the armor class the class actually wears (plate before
            // chain before leather before cloth), so a warrior never shows up dressed in cloth.
            if (tierOne)
            {
                if (!pool.empty())
                {
                    candidates = std::move(pool);
                    break;
                }
                continue;
            }
            candidates.insert(candidates.end(), pool.begin(), pool.end());
        }
        TryEquipBestOf(bot, armorSlots[i], candidates, level);
    }

    TryEquipBestOf(bot, EQUIPMENT_SLOT_NECK, GearPool(bot, 4, 0, 2, level, GearQualityCap(level)), level);
    TryEquipBestOf(bot, EQUIPMENT_SLOT_BACK, GearPool(bot, 4, 1, 16, level, GearQualityCap(level)), level);

    // Split a shared pool into two disjoint (alternating) candidate lists so the two ring and the
    // two trinket slots can never land on the same item id (confirmed live: every bot once got the
    // literal same pair, since only the single closest match was ever offered).
    auto splitAlternating = [](std::vector<uint32> const& pool)
    {
        std::vector<uint32> a, b;
        for (size_t i = 0; i < pool.size(); ++i)
            (i % 2 == 0 ? a : b).push_back(pool[i]);
        return std::make_pair(a, b);
    };

    auto [ringPoolA, ringPoolB] = splitAlternating(GearPool(bot, 4, 0, 11, level, GearQualityCap(level), 10));
    if (!ringPoolA.empty() || !ringPoolB.empty())
    {
        TryEquipBestOf(bot, EQUIPMENT_SLOT_FINGER1, ringPoolA.empty() ? ringPoolB : ringPoolA, level);
        TryEquipBestOf(bot, EQUIPMENT_SLOT_FINGER2, ringPoolB.empty() ? ringPoolA : ringPoolB, level);
    }

    auto [trinketPoolA, trinketPoolB] = splitAlternating(GearPool(bot, 4, 0, 12, level, GearQualityCap(level), 10));
    if (!trinketPoolA.empty() || !trinketPoolB.empty())
    {
        TryEquipBestOf(bot, EQUIPMENT_SLOT_TRINKET1, trinketPoolA.empty() ? trinketPoolB : trinketPoolA, level);
        TryEquipBestOf(bot, EQUIPMENT_SLOT_TRINKET2, trinketPoolB.empty() ? trinketPoolA : trinketPoolB, level);
    }

    // Main hand: one-handers and two-handers compete on score. Two-handers and staves used to be
    // missing from the candidate list entirely (only InventoryType 13 was ever searched), which is
    // why caster bots ended up with no weapon at all.
    static std::pair<uint32, uint32> const mainHandTypes[] = {
        { 0, 13 }, { 4, 13 }, { 7, 13 }, { 13, 13 }, { 15, 13 },   // one-handed axe/mace/sword/fist/dagger
        { 0, 21 }, { 4, 21 }, { 7, 21 }, { 15, 21 },               // main-hand-only variants
        { 1, 17 }, { 5, 17 }, { 6, 17 }, { 8, 17 }, { 10, 17 },   // two-handed axe/mace, polearm, sword, staff
    };
    uint32 weaponCap = GearQualityCap(level);
    std::vector<uint32> mainHand;
    for (auto const& [subclass, invType] : mainHandTypes)
        for (uint32 item : GearPool(bot, 2, subclass, invType, level, weaponCap, 12))
            mainHand.push_back(item);
    TryEquipBestOf(bot, EQUIPMENT_SLOT_MAINHAND, mainHand, level);

    Item* equippedMainHand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
    bool twoHanded = equippedMainHand && equippedMainHand->GetTemplate()->InventoryType == INVTYPE_2HWEAPON;
    if (!twoHanded)
    {
        // Off hand: whatever this bot can actually use there -- a shield for tanks, a held item for
        // casters, a second weapon for anyone the engine says can dual wield. CanEquipNewItem inside
        // TryEquipBestOf filters out everything else.
        uint32 offCap = GearQualityCap(level);
        std::vector<uint32> offHand;
        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        if (BotAI::GetRoleForClassSpec(bot->getClass(), activeSpec) == BotRole::Tank)
            for (uint32 item : GearPool(bot, 4, 6, 14, level, offCap))
                offHand.push_back(item);
        for (uint32 item : GearPool(bot, 4, 0, 23, level, offCap))
            offHand.push_back(item);
        if (bot->CanDualWield())
            for (uint32 subclass : { 0u, 4u, 7u, 13u, 15u })
                for (uint32 invType : { 13u, 22u })
                    for (uint32 item : GearPool(bot, 2, subclass, invType, level, offCap))
                        offHand.push_back(item);
        TryEquipBestOf(bot, EQUIPMENT_SLOT_OFFHAND, offHand, level);
    }

    // Ranged: bows, guns, crossbows, wands and thrown -- again only what the class can equip.
    static std::pair<uint32, uint32> const rangedTypes[] = { { 2, 15 }, { 3, 26 }, { 18, 26 }, { 19, 26 }, { 16, 25 } };
    uint32 rangedCap = GearQualityCap(level);
    std::vector<uint32> ranged;
    for (auto const& [subclass, invType] : rangedTypes)
        for (uint32 item : GearPool(bot, 2, subclass, invType, level, rangedCap))
            ranged.push_back(item);
    TryEquipBestOf(bot, EQUIPMENT_SLOT_RANGED, ranged, level);
}

// Level-bracketed gear-up for a freshly created/levelled bot. Below the heirloom cap the heirloom
// plan runs first and normal gear only closes what it left empty: an heirloom twink where heirlooms
// exist, level-appropriate greens and blues where they do not. That fallback is what stops a slot
// from staying bare for a bot's whole levelling road just because no heirloom covers it.
void GearUpFreshBotForLevel(Player* bot, uint8 level)
{
    if (BotGear::IsHeirloomOnlyLevel(level))
    {
        GearUpWithHeirlooms(bot, level);
        fillingEmptySlots = true;
        GearUpNormalSlots(bot, level);
        fillingEmptySlots = false;
        return;
    }
    GearUpNormalSlots(bot, level);
}

// Profession skills shaped by the bot's personality. CoA lets a character hold every profession,
// so every one is learned, but at values below the level's cap and spread per bot, with the ones
// its personality leans toward (gathering, fishing) kept higher -- which is also what makes Gatherer
// bots the ones able to open the higher-level nodes.
void GrantShapedProfessions(Player* bot, uint8 level)
{
    constexpr uint32 SKILL_WOODCUTTING = 732;
    uint16 cap = uint16(std::max<uint32>(1, std::min<uint32>(450, uint32(level) * 6)));
    uint8 gathering = 50;
    uint8 fishing = 25;
    BotAI::GetProfessionLeans(bot, gathering, fishing);

    for (uint32 skillId : PROFESSION_SKILLS)
    {
        uint32 lo = 35;
        uint32 hi = 80;
        if (skillId == SKILL_HERBALISM || skillId == SKILL_MINING || skillId == SKILL_SKINNING ||
            skillId == SKILL_WOODCUTTING)
        {
            lo = 30 + gathering / 2;
            hi = std::min<uint32>(100, lo + 25);
        }
        else if (skillId == SKILL_FISHING)
        {
            lo = 20 + fishing / 2;
            hi = std::min<uint32>(100, lo + 25);
        }
        uint16 value = uint16(std::max<uint32>(1, uint32(cap) * RandomInt(lo, hi) / 100));
        bot->SetSkill(uint16(skillId), 1, value, cap);
    }
}

// Post-login setup for a freshly cloned population bot. Runs once, from BotMgr::SpawnBot's onReady
// callback -- it needs a real logged-in Player for learnSpell/SetSkill/StoreNewItemInBestSlots. The
// order matters: bags before anything that goes in them, abilities from the book before talents
// (a pick can build on an ability), skills before recipes (recipes are gated on skill).
void ApplyFreshBotSetup(Player* bot, uint8 level, uint32 forcedSpec, std::string const& requestedArchetype)
{
    if (!bot)
        return;
    GearPassScope pass;

    // A level above the server's cap (spawnrandom clones level-80 templates; the cap can be lowered in worldserver.conf)
    // is brought down to the cap instead of stopping the server.
    uint8 serverMaxLevel = sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL);
    level = std::max<uint8>(1, std::min(level, serverMaxLevel));

    // Normally already true, since the level is written into the cloned row; kept for a bot whose
    // row predates that or was edited by hand.
    if (level != bot->GetLevel())
        bot->GiveLevel(level);

    for (int i = 0; i < 4; ++i)
        bot->StoreNewItemInBestSlots(BAG_ITEM_ID, 1);

    BotAI::BotRuleset ruleset = BotAI::GetBotRuleset(bot);
    if (ruleset == BotAI::BotRuleset::Wildcard)
    {
        ApplyWildcardBotSetup(bot, level, requestedArchetype);
    }
    else if (ruleset == BotAI::BotRuleset::Reborn)
    {
        ApplyRebornBotSetup(bot, level, forcedSpec);
    }
    else
    {
        BotProgression::LearnAbilitiesFromBook(bot);

        if (level >= 10)
        {
            uint32 activeSpec = forcedSpec ? forcedSpec : bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
            if (!activeSpec)
            {
                activeSpec = BotTalentBuilds::ChooseSpecForBot(bot);
                if (activeSpec)
                    sBotMgr->LearnSpecialization(bot->GetGUID().GetCounter(), activeSpec, nullptr);
            }
            else
            {
                BotTalentBuilds::ApplyBuildForLevel(bot, level);
            }
        }
    }

    GrantShapedProfessions(bot, level);
    BotProgression::LearnRecipesFromBook(bot);
    BotProgression::GrantCompanions(bot);
    BotProgression::GrantMounts(bot);
    BotTaxi::GrantNodesForLevel(bot);
    BotProgression::ProvisionFood(bot, 20);
    BotProgression::ProvisionPotions(bot, 5);

    GearUpFreshBotForLevel(bot, level);

    // After gear, not before: a fishing pole handed out first went straight into the empty main
    // hand, and the gear-up then destroyed it while equipping a real weapon -- confirmed live on the
    // first test batch. With the weapons already equipped, every tool lands in the bags.
    BotProgression::GrantProfessionTools(bot);

    // Relocate fresh bot to a level-appropriate zone hub instead of leaving it at the cloned template's coordinates
    BotZoneProgression::RelocateBot(bot, true /*force initial relocation*/);

    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: applied fresh-bot setup (level {}, spec {}, {} spells) to '{}'.",
        level, bot->GetPlayerSetting("core.ascension_active_spec", 0).value, bot->GetSpellMap().size(),
        bot->GetName());
}

struct LevelBracket
{
    uint8 low;
    uint8 high;
    uint32 weight;
};

// CoaBots.LeveledSpawn.Brackets, e.g. "1-20:40,21-60:33,61-79:20,80-80:7" -- level ranges with
// relative weights. Malformed entries are skipped; an unusable setting falls back to the default.
std::vector<LevelBracket> LevelBrackets()
{
    static std::string const defaultSpec = "21-60:68,61-79:1,80-80:1";
    auto parse = [](std::string const& spec)
    {
        std::vector<LevelBracket> brackets;
        std::stringstream stream(spec);
        std::string token;
        while (std::getline(stream, token, ','))
        {
            size_t dash = token.find('-');
            size_t colon = token.find(':');
            if (dash == std::string::npos || colon == std::string::npos || colon < dash)
                continue;
            try
            {
                uint32 low = std::stoul(token.substr(0, dash));
                uint32 high = std::stoul(token.substr(dash + 1, colon - dash - 1));
                uint32 weight = std::stoul(token.substr(colon + 1));
                if (low >= 1 && low <= high && high <= 255 && weight)
                    brackets.push_back({ uint8(low), uint8(high), weight });
            }
            catch (std::exception const&)
            {
            }
        }
        return brackets;
    };

    std::vector<LevelBracket> brackets = parse(sConfigMgr->GetOption<std::string>("CoaBots.LeveledSpawn.Brackets",
        defaultSpec));
    return brackets.empty() ? parse(defaultSpec) : brackets;
}

// Weighted level roll for SpawnLeveledBots, driven by CoaBots.LeveledSpawn.Brackets and never above
// the server's max player level (PB-003: exclude brackets above cap before weighted selection).
uint8 RollWeightedLevel(uint8 serverMaxLevel = 80)
{
    std::vector<LevelBracket> const rawBrackets = LevelBrackets();
    std::vector<BotLevelBracketPolicy::Bracket> policyInput;
    policyInput.reserve(rawBrackets.size());
    for (LevelBracket const& b : rawBrackets)
        policyInput.push_back({ b.low, b.high, b.weight });

    std::vector<BotLevelBracketPolicy::Bracket> const brackets =
        BotLevelBracketPolicy::FilterForCap(policyInput, serverMaxLevel);

    uint32 total = 0;
    for (auto const& bracket : brackets)
        total += bracket.weight;

    uint32 roll = RandomInt(1, total);
    for (auto const& bracket : brackets)
    {
        if (roll <= bracket.weight)
            return uint8(RandomInt(bracket.low, bracket.high));
        roll -= bracket.weight;
    }
    return 1;
}

uint32 g_pendingLeveledBotCount = 0;
uint32 g_pendingLeveledBotRequested = 0;
uint32 g_pendingLeveledBotCreated = 0;
uint32 g_pendingLeveledBotThrottleMs = 0;
}

// Standalone so it can be applied to a bot that never went through ApplyFreshBotSetup at all --
// confirmed live: this project's original hand-made test characters (created long before the
// population/leveling system existed) have zero profession skills, since they were never run
// through this path. Safe to call repeatedly (SetSkill on an already-known skill is a no-op
// beyond refreshing the cap). Needs real (BotSpawn-external) linkage, unlike ApplyFreshBotSetup
// above, to be callable from BotCommand.cpp's professiontrainer command.
void GrantAllProfessions(Player* bot, uint8 level)
{
    uint16 cap = uint16(std::max<uint32>(1, std::min<uint32>(450, uint32(level) * 6)));
    for (uint32 skillId : PROFESSION_SKILLS)
        bot->SetSkill(uint16(skillId), 1, cap, cap);

    if (!bot->HasSpell(7620))
        bot->learnSpell(7620);
}

// The equipment slots Player::GetAverageItemLevel() averages -- TABARD, RANGED, OFF HAND and BODY are
// not part of the sum. Tells a group pass that closed every slot from one that only moved the average.
uint32 EmptyAveragedSlotCount(Player* bot)
{
    uint32 empty = 0;
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        if (slot == EQUIPMENT_SLOT_TABARD || slot == EQUIPMENT_SLOT_RANGED || slot == EQUIPMENT_SLOT_OFFHAND ||
            slot == EQUIPMENT_SLOT_BODY)
            continue;
        if (!bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            ++empty;
    }
    return empty;
}

// Level-cap group dressing: a companion that joins a party or raid aims at the leader's tier for as
// long as that group has it, with the target at the leader's average item level +10..15
// (BotGearPolicy). The band is the item level the outfit is ranked towards, not a filter: a piece the
// bot already wears is never traded down for a nearer one, so an over-geared companion keeps its gear
// and the gear-over-target line says so. Only the join event and a leader change run this -- leaving a
// group deliberately changes nothing, and the next group re-dresses the bot against its own leader.
// Returns true when the character was written.
bool GearUpSixtyBotForGroup(Player* bot, float leaderAverageItemLevel)
{
    if (!bot || !bot->IsInWorld() || !bot->GetGroup() || !BotGear::Ready() || BotGear::TrainingLocked(bot) ||
        bot->GetLevel() < BotGearPolicy::HeirloomLevelCap)
        return false;
    GearPassScope pass;

    // A bot that already wears a complete outfit of legal pieces is kept, so a re-invite, a reload or a
    // swap of some other member cannot re-roll it: the group band only ranks what the pool offers, and
    // once the bot wears it there is nothing left to choose.
    bool outfitComplete = !EmptyAveragedSlotCount(bot) && !BotAI::KitGearMismatch(bot);
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END && outfitComplete; ++slot)
    {
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (item && !BotAI::IsProfessionTool(item->GetTemplate()) && !BotGear::Allowed(bot, item->GetTemplate()))
            outfitComplete = false;
    }
    if (BotGear::HasItemLevelBand(bot) && outfitComplete)
        return false;

    float const before = bot->GetAverageItemLevel();
    float const centre = BotGearPolicy::GroupGearBandCentre(leaderAverageItemLevel);
    BotGearPolicy::ItemLevelBand band = BotGearPolicy::GroupGearBand(centre);
    BotGear::SetItemLevelBand(bot, band.low, band.high);

    // Only pieces the bot may not wear at all are dropped here (a class or armour-proficiency change
    // since the piece was equipped). Item level is not a reason to destroy anything any more: the band
    // ranks the pool and OutfitUpgrade refuses trade-downs, so an outfit already above this group's tier
    // is kept and reported instead of being stripped. The test used to be inverted: in-band pieces were
    // moved to the bags and out-of-band ones destroyed, so the pass stripped exactly the gear it wanted.
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!item || BotAI::IsProfessionTool(item->GetTemplate()))
            continue;
        if (!BotGear::Allowed(bot, item->GetTemplate()))
            bot->DestroyItem(INVENTORY_SLOT_BAG_0, slot, true);
    }

    // Same armour-proficiency repair as the tier-one pass: a band above the baseline asks for armour
    // classes these bots were never granted.
    for (uint16 skill : { uint16(SKILL_PLATE_MAIL), uint16(SKILL_MAIL), uint16(SKILL_LEATHER), uint16(SKILL_CLOTH) })
        if (!bot->HasSkill(skill))
            bot->SetSkill(skill, 0, bot->GetMaxSkillValueForLevel(), bot->GetMaxSkillValueForLevel());

    for (uint8 attempt = 0; attempt < 3; ++attempt)
    {
        BotGear::SetItemLevelBand(bot, band.low, band.high);
        GearUpFreshBotForLevel(bot, bot->GetLevel());
        float const current = bot->GetAverageItemLevel();
        if (!EmptyAveragedSlotCount(bot) && current >= leaderAverageItemLevel + float(BotGearPolicy::GroupGearDeltaLow))
            break;
        // Re-centre on the gap the pass left: the pool had nothing inside the band, so the next attempt
        // aims at a lower item level. Only a bot that came out BELOW the target reaches this line --
        // TryEquipBestOf never trades a piece down, so re-centring below a bot that is already above the
        // target would only cost passes.
        BotGearPolicy::ItemLevelBand const next = BotGearPolicy::GroupGearBand(centre + (centre - current));
        if (next.low == band.low && next.high == band.high)
            break;
        band = next;
    }

    float const after = bot->GetAverageItemLevel();
    uint32 bandPieces = 0;
    uint32 overTargetPieces = 0;
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!item || BotAI::IsProfessionTool(item->GetTemplate()))
            continue;
        ItemTemplate const* proto = item->GetTemplate();
        float const adjusted = proto->GetItemLevelIncludingQuality(bot->GetLevel());
        if (band.Contains(adjusted))
            ++bandPieces;
        if (BotGearPolicy::OverTarget(adjusted, centre))
            ++overTargetPieces;
    }
    LOG_INFO("module.coa-playerbots.gear",
        "Gear: '{}' (level {}) dressed for its group: leader average item level {:.1f}, target {:.1f}, average {:.1f} -> {:.1f}, band {}-{}, band-matched pieces {}, pieces 15 or more above the target {}, averaged slots empty {}.",
        bot->GetName(), uint32(bot->GetLevel()), leaderAverageItemLevel, centre, before, after, uint32(band.low),
        uint32(band.high), bandPieces, overTargetPieces, EmptyAveragedSlotCount(bot));
    if (bandPieces == 0)
        LOG_WARN("module.coa-playerbots.gear",
            "Gear: '{}' group band {}-{} matched no worn piece; kept the pieces nearest the target this realm's pool has: pieces 15 or more above it {}, averaged slots empty {}, average {:.1f}, target {:.1f}-{:.1f}.",
            bot->GetName(), uint32(band.low), uint32(band.high), overTargetPieces, EmptyAveragedSlotCount(bot), after,
            leaderAverageItemLevel + float(BotGearPolicy::GroupGearDeltaLow),
            leaderAverageItemLevel + float(BotGearPolicy::GroupGearDeltaHigh));
    else if (!BotGearPolicy::WithinGroupGearTarget(after, leaderAverageItemLevel) && overTargetPieces == 0)
        LOG_WARN("module.coa-playerbots.gear",
            "Gear: '{}' landed outside the group target {:.1f}-{:.1f}; the closest band this realm's item pool has is {}-{}.",
            bot->GetName(), leaderAverageItemLevel + float(BotGearPolicy::GroupGearDeltaLow),
            leaderAverageItemLevel + float(BotGearPolicy::GroupGearDeltaHigh), uint32(band.low), uint32(band.high));

    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    bot->SaveToDB(trans, false, false);
    CharacterDatabase.CommitTransaction(trans);
    return true;
}

// A level 60 bot aims for tier-one epics: the outfit target BotGear::ItemLevelTarget returns for a
// solo bot. Nothing enforces it, so this only decides whether a pass is needed at all -- a complete
// outfit of legal pieces is left alone, and that is what keeps a second call from writing the character.
bool GearUpSixtyBotForTierOne(Player* bot)
{
    if (!bot || !bot->IsInWorld() || !BotGear::Ready() || BotGear::TrainingLocked(bot) ||
        bot->GetLevel() < BotGearPolicy::HeirloomLevelCap)
        return false;

    // A grouped bot wears the band its group pass chose until the next group replaces it: the tier-one
    // target would otherwise re-rank that outfit on the next repair pass.
    if (BotGear::HasItemLevelBand(bot))
        return false;

    bool needsPass = BotAI::KitGearMismatch(bot);
    // Every slot Player::GetAverageItemLevel() counts and every class can wear. OFFHAND and RANGED are
    // deliberately absent: a two-hander or a class with no ranged type legitimately has neither, and a
    // pass per repair would never end.
    static uint8 const mustHave[] = {
        EQUIPMENT_SLOT_HEAD, EQUIPMENT_SLOT_SHOULDERS, EQUIPMENT_SLOT_CHEST, EQUIPMENT_SLOT_WAIST, EQUIPMENT_SLOT_LEGS,
        EQUIPMENT_SLOT_FEET, EQUIPMENT_SLOT_WRISTS, EQUIPMENT_SLOT_HANDS, EQUIPMENT_SLOT_MAINHAND,
        EQUIPMENT_SLOT_NECK, EQUIPMENT_SLOT_BACK, EQUIPMENT_SLOT_FINGER1, EQUIPMENT_SLOT_FINGER2,
        EQUIPMENT_SLOT_TRINKET1, EQUIPMENT_SLOT_TRINKET2,
    };
    for (uint8 slot : mustHave)
        if (!needsPass && !bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            needsPass = true;
    for (uint8 slot = EQUIPMENT_SLOT_START; !needsPass && slot < EQUIPMENT_SLOT_END; ++slot)
    {
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (item && !BotAI::IsProfessionTool(item->GetTemplate()) &&
            !BotGear::Allowed(bot, item->GetTemplate()))
            needsPass = true;
    }
    if (!needsPass)
    {
        LOG_DEBUG("module.coa-playerbots.gear",
            "Gear: '{}' (level {}) already wears a complete outfit (tier-one target ilvl {}-{}).", bot->GetName(),
            uint32(bot->GetLevel()), uint32(BotGearPolicy::TierOneItemLevelLow),
            uint32(BotGearPolicy::TierOneItemLevelHigh));
        return false;
    }

    // Armour proficiency is a skill gate in Player::CanUseItem(Item*): an epic set assigns its bearer a
    // whole armour class, so grant the skill for the class the outfit is built from. Bots never gain
    // these from a trainer/book, and without them every armour piece lands back in the bags.
    for (uint16 skill : { uint16(SKILL_PLATE_MAIL), uint16(SKILL_MAIL), uint16(SKILL_LEATHER), uint16(SKILL_CLOTH) })
        if (!bot->HasSkill(skill))
            bot->SetSkill(skill, 0, bot->GetMaxSkillValueForLevel(), bot->GetMaxSkillValueForLevel());

    float const before = bot->GetAverageItemLevel();
    GearUpFreshBotForLevel(bot, bot->GetLevel());
    float const after = bot->GetAverageItemLevel();
    LOG_INFO("module.coa-playerbots.gear",
        "Gear: '{}' (level {}) geared towards the tier-one target (ilvl {}-{}), average item level {:.1f} -> {:.1f}.",
        bot->GetName(), uint32(bot->GetLevel()), uint32(BotGearPolicy::TierOneItemLevelLow),
        uint32(BotGearPolicy::TierOneItemLevelHigh), before, after);

    // Same shape as the other gear writes: one transaction, character row before its inventory rows.
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    bot->SaveToDB(trans, false, false);
    CharacterDatabase.CommitTransaction(trans);
    return true;
}
void GearUpForTraining(Player* bot)
{
    if (!bot)
        return;
    GearPassScope pass;
    // Training only: empty every equipment slot, then run the same level-bracketed gear-up fresh bots get, so the result
    // shows what the live scoring picks (the normal training loadout is a fixed plan and never touches ScoreItemForBot).
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        if (bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            bot->DestroyItem(INVENTORY_SLOT_BAG_0, slot, true);
    GearUpFreshBotForLevel(bot, bot->GetLevel());
}

// Why the bot's gear does not suit it, or an empty string when it does.
std::string GearRefitReason(Player* bot)
{
    if (!bot || BotGear::TrainingLocked(bot))
        return {};
    uint8 const level = bot->GetLevel();
    // Same slot list as GearUpSixtyBotForTierOne's: every averaged slot a class can wear, so a bot that
    // lost its neck or a ring asks for a refill instead of walking around with a hole in the outfit.
    static uint8 const mustHave[] = {
        EQUIPMENT_SLOT_HEAD, EQUIPMENT_SLOT_SHOULDERS, EQUIPMENT_SLOT_CHEST, EQUIPMENT_SLOT_WAIST, EQUIPMENT_SLOT_LEGS,
        EQUIPMENT_SLOT_FEET, EQUIPMENT_SLOT_WRISTS, EQUIPMENT_SLOT_HANDS, EQUIPMENT_SLOT_NECK, EQUIPMENT_SLOT_BACK,
        EQUIPMENT_SLOT_FINGER1, EQUIPMENT_SLOT_FINGER2, EQUIPMENT_SLOT_TRINKET1, EQUIPMENT_SLOT_TRINKET2,
    };
    for (uint8 slot : mustHave)
        if (!bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            return Acore::StringFormat("slot {} is empty", uint32(slot));

    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!item)
            continue;
        ItemTemplate const* proto = item->GetTemplate();
        if (!BotAI::IsProfessionTool(proto) && proto->RequiredLevel > level)
            return Acore::StringFormat("slot {} holds an item for level {}", uint32(slot), uint32(proto->RequiredLevel));
    }
    if (BotAI::KitGearMismatch(bot))
        return "the weapon type the spells need is not equipped";
    return {};
}

bool NeedsGearRefit(Player* bot)
{
    return !GearRefitReason(bot).empty();
}

void RepairGear(Player* bot)
{
    if (!bot || !BotGear::Ready() || BotGear::TrainingLocked(bot))
        return;
    GearPassScope pass;
    // At the cap the outfit aims at tier one; that pass logs and saves on its own, and the generic
    // repair below then only has to deal with slots that are still empty.
    GearUpSixtyBotForTierOne(bot);
    repairingGear = true;
    GearUpFreshBotForLevel(bot, bot->GetLevel());
    repairingGear = false;
    // The pass above only fills slots whose piece is not allowed. A suitable kit is a different question: replace a piece
    // when the level-bracketed pool has a better one for this bot (TryEquipBestOf only swaps for a higher score).
    if (std::string const reason = GearRefitReason(bot); !reason.empty())
    {
        GearUpFreshBotForLevel(bot, bot->GetLevel());
        LOG_INFO("module.coa-playerbots.gear", "GearRefit: '{}' (class {}, level {}): {} -> {}.", bot->GetName(), uint32(bot->getClass()),
            uint32(bot->GetLevel()), reason, GearRefitReason(bot).empty() ? "fixed" : GearRefitReason(bot));
    }
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            if (!BotAI::IsProfessionTool(item->GetTemplate()) && !BotGear::Allowed(bot, item->GetTemplate()))
                BotGear::PreserveSlot(bot, slot);
}

void SpawnLeveledBots(uint32 requestedCount, ChatHandler* handler)
{
    if (!sBotMgr->BotsEnabled())
    {
        if (handler)
            handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
        return;
    }

    uint32 maxCount = sConfigMgr->GetOption<uint32>("CoaBots.RandomSpawn.MaxCount", 1000);
    uint32 count = requestedCount;
    if (count > maxCount * 2) // this path is requested in bigger batches (1000-1500) than plain spawnrandom
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: clamping requested {} leveled bots to {}."), count, maxCount * 2);
        count = maxCount * 2;
    }
    if (count == 0)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: nothing to do (count is 0)."));
        return;
    }

    if (GetClassTemplateRoster(true, true).empty())
    {
        if (handler)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: no usable template characters found (need at least one level 80+ character "
                "per class, not on account 1)."));
        return;
    }
    if (CharacterColumns().empty())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: could not read the characters table schema, aborting."));
        return;
    }

    if (handler)
    {
        if (g_pendingLeveledBotCount)
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: {} leveled bot(s) already queued from an earlier request -- adding {} more."),
                g_pendingLeveledBotCount, count);
        else
            handler->PSendSysMessage(
                BotStrings::Tr("BotMgr: queued {} leveled bot(s) (levels per CoaBots.LeveledSpawn.Brackets) for gradual spawn "
                "({} every {}ms -- watch Server.log for progress)."),
                count, RandomSpawnBatchSize(), RandomSpawnIntervalMs());
    }

    g_pendingLeveledBotCount += count;
    g_pendingLeveledBotRequested += count;
}

uint32 CancelPendingSpawns()
{
    uint32 cancelled = g_pendingRandomBotCount + g_pendingLeveledBotCount;
    g_pendingRandomBotCount = 0;
    g_pendingRandomBotRequested = 0;
    g_pendingRandomBotCreated = 0;
    g_pendingLeveledBotCount = 0;
    g_pendingLeveledBotRequested = 0;
    g_pendingLeveledBotCreated = 0;
    return cancelled;
}

void ResetAccountLookupCache()
{
    s_botAccountLookupInitialized = false;
    s_lastBotAccountIndex = 1;
    GetClassTemplateRoster(true, false);
}

void ProcessPendingLeveledBotSpawns(uint32 diff)
{
    if (!sBotMgr->BotsEnabled())
    {
        g_pendingLeveledBotCount = 0;
        g_pendingLeveledBotRequested = 0;
        return;
    }

    if (!g_pendingLeveledBotCount)
        return;

    if (g_pendingLeveledBotThrottleMs > diff)
    {
        g_pendingLeveledBotThrottleMs -= diff;
        return;
    }
    g_pendingLeveledBotThrottleMs = RandomSpawnIntervalMs();

    uint8 serverMaxLevel = sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL);
    uint32 thisBatch = std::min(g_pendingLeveledBotCount, RandomSpawnBatchSize());
    std::vector<uint8> const validRaces = GetValidBotRaces();
    if (validRaces.empty())
    {
        LOG_ERROR("module.coa-playerbots", "BotMgr: no races allowed by bot race configuration; leveled spawn cancelled.");
        g_pendingLeveledBotCount = g_pendingLeveledBotCreated = g_pendingLeveledBotRequested = 0;
        return;
    }
    uint32 started = 0;
    for (uint32 i = 0; i < thisBatch; ++i)
    {
        // Serialised create/login burst -- see CanStartCreateLogin. Whatever does not fit into this
        // tick stays queued and is picked up on the next one instead of piling up concurrent writes.
        if (!CanStartCreateLogin())
            break;

        uint8 level = RollWeightedLevel(serverMaxLevel);
        ObjectGuid::LowType newGuid = 0;
        constexpr uint32 MAX_RACE_ATTEMPTS = 10;
        for (uint32 attempt = 0; attempt < MAX_RACE_ATTEMPTS && !newGuid; ++attempt)
        {
            uint8 race = validRaces[RandomInt(0, validRaces.size() - 1)];
            newGuid = CreateBotClone(race, nullptr, level, 0, 0, "",
                BotCreationPolicy::Source::ExplicitAdminCommand, true);
        }

        if (!newGuid)
        {
            LOG_ERROR("module.coa-playerbots",
                "BotMgr: leveled gradual spawn failed to create a bot after {} attempts ({} still queued) -- "
                "giving up on the rest rather than spinning on a broken setup.",
                MAX_RACE_ATTEMPTS, g_pendingLeveledBotCount - i);
            g_pendingLeveledBotCount = 0;
            g_pendingLeveledBotCreated = 0;
            g_pendingLeveledBotRequested = 0;
            return;
        }

        ++g_pendingLeveledBotCreated;
        ++started;
        BeginCreateLogin();
        sBotMgr->SpawnBot(newGuid, nullptr, [level](Player* bot)
        {
            ApplyFreshBotSetup(bot, level);
            SettleCreateLogin();
        });
    }

    if (!started)
    {
        // Blocked by the serialisation gate, not by a broken setup: retry next tick, not next
        // full interval, so the queue still drains at a decent rate.
        g_pendingLeveledBotThrottleMs = 0;
        return;
    }

    g_pendingLeveledBotCount -= started;

    if (!g_pendingLeveledBotCount)
    {
        LOG_INFO("module.coa-playerbots", "BotMgr: leveled gradual spawn finished -- created {} of {} requested bots.",
            g_pendingLeveledBotCreated, g_pendingLeveledBotRequested);
        g_pendingLeveledBotCreated = 0;
        g_pendingLeveledBotRequested = 0;
    }
}
ObjectGuid::LowType SpawnClassBot(uint8 classId, uint8 race, uint8 level, ChatHandler* handler)
{
    GetClassTemplateRoster(false, true);
    ObjectGuid::LowType guid = CreateClassBot(classId, race, level, handler,
        BotCreationPolicy::Source::TrainingArena);
    if (guid) sBotMgr->SpawnBot(guid, handler, [level](Player* bot) { ApplyFreshBotSetup(bot, level); });
    return guid;
}

bool HasPendingRandomSpawns()
{
    return g_pendingRandomBotCount > 0 || g_pendingLeveledBotCount > 0;
}

}

bool BotSpawn::IsClassExcluded(uint8 classId)
{
    return IsBotClassExcluded(classId);
}

void BotSpawn::FreshenBot(Player* bot, uint8 level)
{
    if (!bot)
        return;

    if (IsBotClassExcluded(bot->getClass()))
    {
        LOG_INFO("module.coa-playerbots",
            "BotMgr: refusing to freshen '{}' -- class {} is excluded from the companion pool.",
            bot->GetName(), uint32(bot->getClass()));
        return;
    }

    uint8 targetLevel = level ? level : bot->GetLevel();
    uint32 const spellsBefore = uint32(bot->GetSpellMap().size());

    // The roster owns the role and the role owns the specialization. When a stored specialization
    // disagrees with what the roster asks for, re-apply it through the real learn-specialization
    // path first: otherwise the bot keeps restoring a rotation that does not match its role.
    BotRoleRoster::Assigned assigned;
    if (BotRoleRoster::Find(bot->GetGUID().GetCounter(), assigned))
    {
        BotRole const targetRole = assigned.role == BotRoleRoster::Role::Tank ? BotRole::Tank
            : assigned.role == BotRoleRoster::Role::Healer ? BotRole::Healer
            : BotRole::Dps;
        uint32 const targetSpec = BotAI::FindSpecForRole(bot->getClass(), targetRole, assigned.spec);
        uint32 const storedSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        if (targetSpec && storedSpec != targetSpec)
        {
            LOG_INFO("module.coa-playerbots", "BotMgr: freshening '{}' onto the roster specialization {} ({} stored).",
                bot->GetName(), targetSpec, storedSpec);
            sBotMgr->LearnSpecialization(bot->GetGUID().GetCounter(), targetSpec, nullptr);
        }
    }

    ApplyFreshBotSetup(bot, targetLevel);
    bot->SaveToDB(false, false);

    LOG_INFO("module.coa-playerbots",
        "BotMgr: freshened '{}' (level {}, {} spells, {} before).",
        bot->GetName(), uint32(bot->GetLevel()), uint32(bot->GetSpellMap().size()), spellsBefore);
}
