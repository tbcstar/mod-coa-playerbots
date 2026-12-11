#include "BotRoleRoster.h"

#include "DatabaseEnv.h"
#include "Field.h"
#include "QueryResult.h"
#include "Log.h"
#include <unordered_map>
#include <unordered_set>

namespace
{
    bool s_tableChecked = false;
    bool s_tableReady = false;
    std::unordered_map<uint32, BotRoleRoster::Assigned> s_cache;
    std::unordered_set<uint32> s_knownMissing;

    void EnsureTable()
    {
        if (s_tableChecked)
            return;
        s_tableChecked = true;
        try
        {
            CharacterDatabase.DirectExecute(
                "CREATE TABLE IF NOT EXISTS coa_bot_role ("
                "  guid INT UNSIGNED NOT NULL PRIMARY KEY,"
                "  role VARCHAR(8) NOT NULL,"
                "  spec INT UNSIGNED NOT NULL DEFAULT 0,"
                "  updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP"
                ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;");
            s_tableReady = true;
            LOG_INFO("module.coa-playerbots",
                "BotRoleRoster: coa_bot_role table is ready (role/spec assignment store).");
        }
        catch (std::exception const& error)
        {
            s_tableReady = false;
            LOG_WARN("module.coa-playerbots",
                "BotRoleRoster: coa_bot_role unavailable ({}); role assignment persistence is off for this session.",
                error.what());
        }
    }
}

namespace BotRoleRoster
{
bool Ready()
{
    EnsureTable();
    return s_tableReady;
}

bool Find(uint32 botGuid, Assigned& out)
{
    auto it = s_cache.find(botGuid);
    if (it != s_cache.end())
    {
        out = it->second;
        return true;
    }
    if (s_knownMissing.count(botGuid))
        return false;
    if (!Ready())
        return false;

    try
    {
        QueryResult result = CharacterDatabase.Query("SELECT role, spec FROM coa_bot_role WHERE guid = {}", botGuid);
        if (!result)
        {
            s_knownMissing.insert(botGuid);
            return false;
        }

        Assigned assigned;
        Role role = Role::Dps;
        Field* fields = result->Fetch();
        if (!ParseRole(fields[0].Get<std::string>(), role))
        {
            s_knownMissing.insert(botGuid);
            return false;
        }
        assigned.role = role;
        assigned.spec = fields[1].Get<uint32>();
        s_cache[botGuid] = assigned;
        out = assigned;
        return true;
    }
    catch (std::exception const& error)
    {
        LOG_WARN("module.coa-playerbots", "BotRoleRoster: read failed for {}: {}", botGuid, error.what());
        return false;
    }
}

bool Assign(uint32 botGuid, Role role, uint32 spec, uint32 /*batchTag*/)
{
    if (!Ready())
        return false;
    try
    {
        CharacterDatabase.DirectExecute(
            "INSERT INTO coa_bot_role (guid, role, spec) VALUES ({}, '{}', {}) "
            "ON DUPLICATE KEY UPDATE role = VALUES(role), spec = VALUES(spec)",
            botGuid, RoleName(role), spec);
        s_knownMissing.erase(botGuid);
        s_cache[botGuid] = Assigned{role, spec};
        return true;
    }
    catch (std::exception const& error)
    {
        LOG_WARN("module.coa-playerbots", "BotRoleRoster: write failed for {}: {}", botGuid, error.what());
        return false;
    }
}

void Forget(uint32 botGuid)
{
    s_cache.erase(botGuid);
    s_knownMissing.erase(botGuid);
}

uint32 CachedCount(Role role)
{
    uint32 count = 0;
    for (auto const& [guid, assigned] : s_cache)
        if (assigned.role == role)
            ++count;
    return count;
}

std::vector<std::pair<uint32, Assigned>> LoadAll()
{
    std::vector<std::pair<uint32, Assigned>> rows;
    if (!Ready())
        return rows;

    try
    {
        QueryResult result = CharacterDatabase.Query("SELECT guid, role, spec FROM coa_bot_role ORDER BY guid");
        if (!result)
            return rows;
        do
        {
            Field* fields = result->Fetch();
            uint32 guid = fields[0].Get<uint32>();
            Role role = Role::Dps;
            if (!ParseRole(fields[1].Get<std::string>(), role))
                continue;
            Assigned assigned;
            assigned.role = role;
            assigned.spec = fields[2].Get<uint32>();
            s_cache[guid] = assigned;
            s_knownMissing.erase(guid);
            rows.emplace_back(guid, assigned);
        } while (result->NextRow());
    }
    catch (std::exception const& error)
    {
        LOG_WARN("module.coa-playerbots", "BotRoleRoster: LoadAll failed: {}", error.what());
    }
    return rows;
}
}
