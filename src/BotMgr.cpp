#include "BotPerformance.h"
#include "BotStrings.h"
#include "BotScheduling.h"
#include "BotWorkBudget.h"
#include "training/TrainingArenaManager.h"
#include "engine/BotDebugLog.h"
#include "BotMgr.h"
#include "BotClassPool.h"
#include "BotAddonChat.h"
#include "BotProtectionPolicy.h"
#include "BotProgression.h"
#include "BotGear.h"
#include <algorithm>
#include <array>
#include <cctype>
#include "AccountMgr.h"
#include "AscensionClassServiceBridge.h"
#include "AscensionCoATalentData.h"
#include "BotAI.h"
#include "BotFollowGuards.h"
#include "humanlike/DecisionScheduler.h"
#include "humanlike/AdaptiveBudget.h"
#include "BotMovement.h"
#include "BotBattlegroundAI.h"
#include "BotEconomy.h"
#include "engine/SpecStrategyRegistry.h"
#include "engine/ActionEvaluator.h"
#include "BotSpawnRandom.h"
#include "BotBattlegroundFill.h"
#include "Battleground.h"
#include "BattlegroundMgr.h"
#include "LFGMgr.h"
#include "BotTalentBuilds.h"
#include "BotRoleSwitch.h"
#include "engine/BotRuleset.h"
#include "engine/SpellResolver.h"
#include "BotZoneProgression.h"
#include "WorldBrain.h"
#include "world/WorldParties.h"
#include "world/WorldReservations.h"
#include "world/encounters/WorldEncounterDirector.h"
#include "ClassSpecRoles.h"
#include "CellImpl.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "Config.h"
#include "Corpse.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Group.h"
#include "GroupMgr.h"
#include "GroupScript.h"
#include "engine/GroupDirector.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "LFGMgr.h"
#include "WorldSessionMgr.h"
#include "GuildPackets.h"
#include <chrono>
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Log.h"
#include "GameTime.h"
#include "LootMgr.h"
#include "Mail.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PetDefines.h"
#include "Player.h"
#include "PlayerScript.h"
#include "QueryHolder.h"
#include "Realm.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "TradeData.h"
#include "SpellAuraDefines.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Unit.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"

namespace
{
    // A client without the custom races patch crashes on a unit of race 12 or above; the world refuses them.
    bool CustomRacesOff()
    {
        return !sConfigMgr->GetOption<bool>("CoACustomRaces.Enable", false);
    }
}

namespace
{
// Acore::NearestHostileUnitCheck (GridNotifiers.h) does exactly this shrinking-radius
// "nearest" search already, but its constructor only accepts a Creature const* -- a bot is a
// Player, so it can't be reused directly. This is the same check, generalized to any Unit.
class NearestHostileUnitInObjectRangeCheck
{
public:
    explicit NearestHostileUnitInObjectRangeCheck(Unit const* me, float range) : _me(me), _range(range) { }
    bool operator()(Unit* u)
    {
        if (!_me->IsWithinDistInMap(u, _range, true, false, false))
            return false;
        if (!_me->IsValidAttackTarget(u))
            return false;
        _range = _me->GetDistance(u); // shrink the search radius to the closest hit so far
        return true;
    }

private:
    Unit const* _me;
    float _range;
};

char const* RoleToString(BotRole role)
{
    switch (role)
    {
        case BotRole::Tank: return "tank";
        case BotRole::Healer: return "healer";
        case BotRole::Support: return "support";
        case BotRole::Dps: default: return "dps";
    }
}

// Chinese labels for player-facing feedback. RoleToString() stays the protocol token sent to
// the addon (BOTS:/ROLES:/SPEC: lines) and must not be translated.
char const* RoleToChineseName(BotRole role)
{
    switch (role)
    {
        case BotRole::Tank: return "坦克";
        case BotRole::Healer: return "治疗";
        case BotRole::Support: return "辅助";
        case BotRole::Dps: default: return "输出";
    }
}

// The Stormbringer kit leaves three auras on the character: its two permanent class passives and
// the Stormcloud debuff. All three are written to character_aura by SaveToDB, and the elemental and
// lightning visuals they drive outlive the bot. Player::_SaveAuras() rewrites every character_aura
// row of the guid from what the Player still holds, so dropping them in memory before a logout is
// the one place that keeps them from being saved again. Class 16 is excluded from the pool, so a
// normal spawn never reaches this -- it exists to sweep bots that were already online.
constexpr uint32 STORMBRINGER_RESIDUAL_AURAS[] = { 573436, 524954, 801859 };

void StripStormbringerResidualAuras(Player* bot)
{
    if (!bot)
        return;

    for (uint32 spellId : STORMBRINGER_RESIDUAL_AURAS)
        bot->RemoveAurasDueToSpell(spellId);
}

// itemEntry -> every learned-spell id with a SPELL_EFFECT_CREATE_ITEM effect producing it.
// Built once (first CraftOrder call) by scanning the full spell store -- crafting orders are
// rare, one-off events, not a per-tick operation, so a one-time O(spell count) scan is cheap
// relative to how infrequently this runs, and far simpler than trying to reach the same data
// through SkillLineAbility/profession bookkeeping this module doesn't otherwise track. A bot
// merely *knowing* the resulting spell (Player::HasSpell) already proves it leveled the right
// profession to the right skill -- no separate skill-level check needed.
std::unordered_map<uint32, std::vector<uint32>> const& CraftingRecipeIndex()
{
    static std::unordered_map<uint32, std::vector<uint32>> index = []
    {
        std::unordered_map<uint32, std::vector<uint32>> map;
        for (uint32 id = 0; id < sSpellMgr->GetSpellInfoStoreSize(); ++id)
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            if (!info)
                continue;
            for (SpellEffectInfo const& effect : info->GetEffects())
                if (effect.Effect == SPELL_EFFECT_CREATE_ITEM && effect.ItemType)
                    map[effect.ItemType].push_back(id);
        }
        return map;
    }();
    return index;
}

// Trade Goods (item_template.class = 7) subclass -> the gather-order category name the addon
// shows. Subclass 8 (Meat) also covers raw fish -- WotLK's own DB never splits them into
// separate subclasses -- so entries in that subclass get a real, data-driven split below
// instead of a name-guess: an item present in fishing_loot_template is Fish, anything else in
// that subclass is Meat.
struct GatherCategoryItem
{
    uint32 entry;
    std::string name;
};

// category name -> every Trade Goods item this realm's own loot tables actually let a bot
// obtain by gathering/looting on its own (no bot AI targets a specific item -- TryStartGathering
// opens whatever herbalism/mining node it finds, TryProcessPendingLoot takes whatever a kill
// drops -- so GuildGather's "order N of item X" is a background wait against opportunistic
// pickup either way; this catalog only exists so the addon can offer a real, obtainable item
// instead of the player typing an arbitrary id). Sourced from a single one-time query joining
// item_template against gameobject_loot_template (herb/ore nodes), skinning_loot_template
// (hides/meat from skinning), fishing_loot_template (raw fish), and creature_loot_template
// (humanoid cloth drops, beast meat) -- deliberately excludes refined/crafted items in the same
// subclasses (bars, bolts, cured leather) since those only ever come from a crafting cast, never
// from anything a bot's autonomous gathering loop can produce, which a plain class/subclass
// filter alone would have wrongly included. Built once and cached -- confirmed via EXPLAIN this
// runs in ~0.1s as a JOIN (a correlated-EXISTS version of the same query took ~9.5s against this
// realm's live creature_loot_template, unacceptable for anything running on the map thread).
std::unordered_map<std::string, std::vector<GatherCategoryItem>> const& GatherableCatalog()
{
    static std::unordered_map<std::string, std::vector<GatherCategoryItem>> catalog = []
    {
        std::unordered_map<std::string, std::vector<GatherCategoryItem>> map;
        QueryResult result = WorldDatabase.Query(
            "SELECT it.entry, it.name, it.subclass, (fi.item IS NOT NULL) AS is_fish "
            "FROM item_template it "
            "JOIN (SELECT item FROM gameobject_loot_template UNION SELECT item FROM skinning_loot_template "
            "UNION SELECT item FROM fishing_loot_template UNION SELECT item FROM creature_loot_template) src "
            "ON src.item = it.entry "
            "LEFT JOIN (SELECT DISTINCT item FROM fishing_loot_template) fi ON fi.item = it.entry "
            "WHERE it.class = 7 AND it.subclass IN (5,6,7,8,9) "
            "AND it.name NOT LIKE '%MISSING%' AND it.name NOT LIKE 'Z:%' "
            "ORDER BY it.subclass, it.RequiredLevel, it.entry");
        if (result)
        {
            do
            {
                Field* fields = result->Fetch();
                uint32 entry = fields[0].Get<uint32>();
                std::string name = fields[1].Get<std::string>();
                uint32 subclass = fields[2].Get<uint32>();
                bool isFish = fields[3].Get<bool>();

                char const* category = "misc";
                switch (subclass)
                {
                    case 5: category = "cloth"; break;
                    case 6: category = "leather"; break;
                    case 7: category = "ore"; break;
                    case 9: category = "herb"; break;
                    case 8: category = isFish ? "fish" : "meat"; break;
                }
                map[category].push_back({ entry, std::move(name) });
            } while (result->NextRow());
        }
        return map;
    }();
    return catalog;
}

// Tries `fromWhereSql` (a full FROM..WHERE clause selecting map/position_x/position_y/position_z
// as its first four columns, table aliased __t, any item-entry placeholder already substituted)
// restricted to the bot's own current map
// first, closest candidate to its current position -- so the order this feeds into ends up
// something a bot can walk to, not a random jump to the far side of the same continent. Only
// falls back to a random spot on any of the other three continents if nothing on the current map
// qualifies at all, since a cross-map trip has no walkable equivalent (no automated boat/zeppelin
// travel exists here) and a teleport is genuinely the only option left.
bool PickNearestThenAnyLocation(std::string const& fromWhereSql, uint32 currentMapId, float currentX, float currentY,
    uint32& mapId, float& x, float& y, float& z)
{
    QueryResult nearRes = WorldDatabase.Query(
        (fromWhereSql + " AND __t.map = {} ORDER BY POW(__t.position_x - {}, 2) + POW(__t.position_y - {}, 2) ASC LIMIT 1").c_str(),
        currentMapId, currentX, currentY);
    QueryResult res = nearRes ? std::move(nearRes) : WorldDatabase.Query(
        (fromWhereSql + " AND __t.map IN (0, 1, 530, 571) ORDER BY RAND() LIMIT 1").c_str());
    if (!res)
        return false;

    Field* fields = res->Fetch();
    mapId = fields[0].Get<uint32>();
    x = fields[1].Get<float>();
    y = fields[2].Get<float>();
    z = fields[3].Get<float>();
    return true;
}

// currentMapId/currentX/currentY: the bot's own position right now, so a same-continent result
// can be walked to instead of always being a fresh teleport (see PickNearestThenAnyLocation and,
// for the caller side, GuildGather/RetryGuildGatherLocation only teleporting on an actual map
// change now). Confirmed live 2026-09-29 as a real problem: re-resolving on every retry with a
// pure `ORDER BY RAND()` had bots (and, at fleet scale, dozens of them) teleport-hopping node to
// node/hole to hole instantly with no travel time at all.
bool ResolveGatherLocationForItem(uint32 itemEntry, uint32 currentMapId, float currentX, float currentY,
    uint32& mapId, float& x, float& y, float& z)
{
    // 1. Try gameobject loot (mining, herbalism, chests)
    if (PickNearestThenAnyLocation(
            "SELECT __t.map, __t.position_x, __t.position_y, __t.position_z "
            "FROM gameobject __t "
            "JOIN gameobject_template gt ON __t.id = gt.entry "
            "JOIN gameobject_loot_template glt ON gt.data1 = glt.Entry "
            "WHERE glt.Item = " + std::to_string(itemEntry),
        currentMapId, currentX, currentY, mapId, x, y, z))
        return true;

    // 2. Try creature loot (cloth, meat)
    if (PickNearestThenAnyLocation(
            "SELECT __t.map, __t.position_x, __t.position_y, __t.position_z "
            "FROM creature __t "
            "JOIN creature_template ct ON __t.id = ct.entry "
            "JOIN creature_loot_template clt ON ct.lootid = clt.Entry "
            "WHERE clt.Item = " + std::to_string(itemEntry),
        currentMapId, currentX, currentY, mapId, x, y, z))
        return true;

    // 3. Try skinning loot (leather)
    if (PickNearestThenAnyLocation(
            "SELECT __t.map, __t.position_x, __t.position_y, __t.position_z "
            "FROM creature __t "
            "JOIN creature_template ct ON __t.id = ct.entry "
            "JOIN skinning_loot_template slt ON ct.skinloot = slt.Entry "
            "WHERE slt.Item = " + std::to_string(itemEntry),
        currentMapId, currentX, currentY, mapId, x, y, z))
        return true;

    // 4. Try fishing loot. A `game_tele` entry (the old fallback here) is just "somewhere someone
    // once wanted to teleport to" -- no guarantee of being anywhere near water, which is the one
    // thing TryStartFishing's own FindNearbyWater can't fix (it only samples a ring around
    // wherever the bot already is). A real GameObjectTemplate type 25 (FISHINGHOLE) spawn is
    // guaranteed to actually sit in water, so use one of those instead. It doesn't need to be a
    // hole that happens to yield this exact item -- open-water fishing (the real SPELL_FISHING
    // cast TryStartFishing uses) resolves its own loot from the zone the bobber lands in, same as
    // a real player fishing there, regardless of which pool (if any) is nearby.
    QueryResult fiRes = WorldDatabase.Query(
        "SELECT entry FROM fishing_loot_template WHERE item = {} LIMIT 1", itemEntry);
    if (fiRes && PickNearestThenAnyLocation(
            "SELECT __t.map, __t.position_x, __t.position_y, __t.position_z "
            "FROM gameobject __t JOIN gameobject_template gt ON gt.entry = __t.id "
            "WHERE gt.type = 25",
            currentMapId, currentX, currentY, mapId, x, y, z))
        return true;

    return false;
}

bool CrafterHasReagentsFor(Player* crafter, SpellInfo const* spellInfo)
{
    for (uint8 i = 0; i < MAX_SPELL_REAGENTS; ++i)
    {
        if (spellInfo->Reagent[i] <= 0 || !spellInfo->ReagentCount[i])
            continue;
        if (crafter->GetItemCount(uint32(spellInfo->Reagent[i]), false) < spellInfo->ReagentCount[i])
            return false;
    }
    return true;
}

// Mails a single already-in-inventory item stack from `sender` to `receiver`, real MailDraft
// path -- same sequence WorldSession::HandleSendMail uses (item removed from the sender's
// inventory/DB, ownership transferred, then attached to the draft), just without the gold
// cost or a client-authored subject/body. Works whether `receiverCharLowGuid` is online or
// not (MailReceiver's lowguid-only constructor doesn't require a live Player).
void MailCraftedItem(Player* sender, ObjectGuid::LowType receiverCharLowGuid, Item* item, std::string const& subject)
{
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();

    // The item leaves the inventory here and the sender's character row is written at the end of
    // this transaction, so lock that row first (see Player::SaveCharacterRowBeforeInventory).
    sender->SaveCharacterRowBeforeInventory(trans);

    sender->MoveItemFromInventory(item->GetBagSlot(), item->GetSlot(), true);
    item->DeleteFromInventoryDB(trans);
    if (item->GetState() == ITEM_UNCHANGED)
        item->FSetState(ITEM_CHANGED);
    item->SetOwnerGUID(ObjectGuid::Create<HighGuid::Player>(receiverCharLowGuid));
    item->SaveToDB(trans);

    MailDraft(subject, "")
        .AddItem(item)
        .SendMailTo(trans, MailReceiver(receiverCharLowGuid), MailSender(sender), MAIL_CHECK_MASK_COPIED);

    sender->SaveInventoryAndGoldToDB(trans);
    CharacterDatabase.CommitTransaction(trans);
}

struct ProfessionSkillEntry
{
    uint32 skillId;
    char const* name;
};

// The 11 standard WotLK profession skill lines (8 primary crafting/gathering + First
// Aid/Cooking/Fishing) -- stable, well-known skill line ids, not custom to this server.
constexpr ProfessionSkillEntry PROFESSION_SKILLS[] =
{
    { 164, "Blacksmithing" }, { 165, "Leatherworking" }, { 171, "Alchemy" },
    { 182, "Herbalism" },     { 186, "Mining" },         { 197, "Tailoring" },
    { 202, "Engineering" },   { 333, "Enchanting" },     { 393, "Skinning" },
    { 755, "Jewelcrafting" }, { 773, "Inscription" },
    { 129, "First Aid" },     { 185, "Cooking" },        { 356, "Fishing" },
};

}

namespace
{
// Structural bot-account boundary. `coa_bot_accounts` (characters database) is the only source
// of truth for "this account hosts companions". `CoaBots.RandomSpawn.AccountPrefix` is a naming
// convention for accounts this module creates, never a trust signal: a real player's account
// whose name happens to match the prefix is NOT a bot, and a character on an unregistered
// account can never be summoned, controlled, geared or grouped by BotMgr.
//
// The registry lives in the characters database (per realm) on purpose: a companion population
// belongs to one realm, so a stale registration from a test realm cannot leak into production.
struct BotAccountRegistry
{
    std::mutex mutex;
    bool loaded = false;
    std::unordered_set<uint32> accounts;
};

BotAccountRegistry& BotAccountRegistryRef()
{
    static BotAccountRegistry registry;
    return registry;
}

// Caller must hold the registry mutex.
void EnsureBotAccountRegistryLoaded()
{
    BotAccountRegistry& registry = BotAccountRegistryRef();
    if (registry.loaded)
        return;

    CharacterDatabase.DirectExecute(
        "CREATE TABLE IF NOT EXISTS coa_bot_accounts ("
        "accountId INT UNSIGNED NOT NULL PRIMARY KEY, "
        "source VARCHAR(32) NOT NULL DEFAULT '', "
        "createdAt TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP)");

    if (QueryResult result = CharacterDatabase.Query("SELECT accountId FROM coa_bot_accounts"))
    {
        do
        {
            registry.accounts.insert((*result)[0].Get<uint32>());
        } while (result->NextRow());
    }

    registry.loaded = true;
    LOG_INFO("module.coa-playerbots", "BotMgr: {} registered companion account(s) loaded.", registry.accounts.size());
}
} // namespace

bool BotMgr::IsBotAccountId(uint32 accountId)
{
    // Account id 0 is "unknown" and id 1 is the realm's reserved console account -- never a bot,
    // whatever the registry or the name prefix says.
    if (accountId <= 1)
        return false;

    BotAccountRegistry& registry = BotAccountRegistryRef();
    std::lock_guard<std::mutex> lock(registry.mutex);
    if (!registry.loaded)
        EnsureBotAccountRegistryLoaded();
    return registry.accounts.find(accountId) != registry.accounts.end();
}

bool BotMgr::RegisterBotAccount(uint32 accountId, std::string const& source)
{
    if (accountId <= 1)
        return false;

    BotAccountRegistry& registry = BotAccountRegistryRef();
    std::lock_guard<std::mutex> lock(registry.mutex);
    if (!registry.loaded)
        EnsureBotAccountRegistryLoaded();
    if (!registry.accounts.insert(accountId).second)
        return false;

    std::string escapedSource = source.substr(0, 32);
    CharacterDatabase.EscapeString(escapedSource);
    CharacterDatabase.DirectExecute(
        "INSERT IGNORE INTO coa_bot_accounts (accountId, source) VALUES ({}, '{}')", accountId, escapedSource);
    LOG_INFO("module.coa-playerbots", "BotMgr: registered companion account {} ({}).", accountId, source);
    return true;
}

std::vector<uint32> BotMgr::GetRegisteredBotAccountIds()
{
    BotAccountRegistry& registry = BotAccountRegistryRef();
    std::lock_guard<std::mutex> lock(registry.mutex);
    if (!registry.loaded)
        EnsureBotAccountRegistryLoaded();

    std::vector<uint32> ids(registry.accounts.begin(), registry.accounts.end());
    std::sort(ids.begin(), ids.end());
    return ids;
}

namespace
{
// "<prefix><digits>" with a case-insensitive prefix, matching exactly what
// BotSpawnRandom.cpp's FindOrCreateBotAccount creates. Anything else -- including a real player
// who merely picked a name starting with the prefix -- is not adopted.
bool LooksLikeModuleCreatedBotAccount(std::string const& username, std::string const& prefix)
{
    if (prefix.empty() || username.size() <= prefix.size())
        return false;

    auto lower = [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); };
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (lower(username[i]) != lower(prefix[i]))
            return false;

    for (std::size_t i = prefix.size(); i < username.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(username[i])))
            return false;

    return true;
}
} // namespace

void BotMgr::AdoptLegacyBotAccounts(ChatHandler* handler, bool confirm)
{
    std::string const prefix = sConfigMgr->GetOption<std::string>("CoaBots.RandomSpawn.AccountPrefix", "CoaBotHost");

    uint32 invokingAccount = 0;
    if (handler && handler->GetSession())
        invokingAccount = handler->GetSession()->GetAccountId();

    QueryResult result = LoginDatabase.Query(
        "SELECT id, username FROM account WHERE id > 2 AND username LIKE '{}%' ORDER BY id", prefix);
    if (!result)
    {
        if (handler)
            handler->SendSysMessage(BotStrings::Tr("BotMgr: no legacy accounts match the configured prefix; nothing to adopt."));
        return;
    }

    uint32 matched = 0;
    uint32 adopted = 0;
    uint32 skipped = 0;
    std::vector<std::string> preview;

    do
    {
        Field* fields = result->Fetch();
        uint32 const accountId = fields[0].Get<uint32>();
        std::string const username = fields[1].Get<std::string>();

        if (!LooksLikeModuleCreatedBotAccount(username, prefix) || accountId == invokingAccount
            || IsBotAccountId(accountId))
        {
            ++skipped;
            continue;
        }

        ++matched;
        if (confirm)
        {
            if (RegisterBotAccount(accountId, "adopted"))
                ++adopted;
        }
        else if (preview.size() < 20)
            preview.push_back(Acore::StringFormat("{} (id {})", username, accountId));
    } while (result->NextRow());

    LOG_INFO("module.coa-playerbots", "BotMgr: legacy account adoption {} - matched {}, adopted {}, skipped {}.",
        confirm ? "run" : "dry-run", matched, adopted, skipped);

    if (!handler)
        return;

    if (confirm)
    {
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: adopted {} of {} matching legacy bot account(s); {} skipped (already "
            "registered, not module-created, or the invoking account)."), adopted, matched, skipped);
        return;
    }

    handler->PSendSysMessage(BotStrings::Tr("BotMgr: dry run - {} account(s) match the prefix and are not registered yet, {} skipped."),
        matched, skipped);
    for (std::string const& line : preview)
        handler->PSendSysMessage("  {}", line);
    if (matched > preview.size())
        handler->PSendSysMessage(BotStrings::Tr("  ... and {} more."), matched - preview.size());
    handler->SendSysMessage(BotStrings::Tr("BotMgr: pass 'confirm' to register these accounts ('.botcmd adoptbots confirm')."));
}

BotMgr* BotMgr::instance()
{
    static BotMgr instance;
    return &instance;
}

WorldSession* BotMgr::FindBotSession(ObjectGuid::LowType charLowGuid) const
{
    auto itr = _botSessionByLowGuid.find(charLowGuid);
    if (itr != _botSessionByLowGuid.end())
    {
        WorldSession* session = itr->second;
        if (session && session->GetPlayer() && session->GetPlayer()->GetGUID().GetCounter() == charLowGuid)
            return session;
    }
    return nullptr;
}

namespace
{
bool ClampBotLevel(Player* bot)
{
    uint32 const cap = sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL);
    if (!bot || !cap || bot->GetLevel() <= cap || bot->IsInCombat() || !bot->IsAlive())
        return false;
    bot->GiveLevel(static_cast<uint8>(cap));
    bot->SetUInt32Value(PLAYER_XP, 0);
    BotTalentBuilds::ApplyBuildForLevel(bot, bot->GetLevel());
    BotGear::Queue(bot);
    bot->SaveToDB(false, false);
    LOG_INFO("module.coa-playerbots", "BotMgr: clamped '{}' to server level cap {}.", bot->GetName(), cap);
    return true;
}
}

namespace
{
    // The companion population runs without player settings on most servers
    // (EnablePlayerSettings = 0), so the "level before the player group" anchor lives in this
    // module's own characters table instead of PlayerSettingsStore.
    //
    // The table is an optimisation, not a requirement: a read-only account database (or a
    // foreign object under the same name) only disables level persistence for the session and
    // is reported once, instead of taking the module down.
    bool s_ownLevelTableReady = false;
    bool s_ownLevelTableChecked = false;
    bool s_ownLevelPersistence = false;

    void EnsureOwnLevelTable()
    {
        if (s_ownLevelTableChecked)
            return;
        s_ownLevelTableChecked = true;
        try
        {
            CharacterDatabase.DirectExecute(
                "CREATE TABLE IF NOT EXISTS coa_bot_own_levels ("
                "  guid INT UNSIGNED NOT NULL PRIMARY KEY,"
                "  level TINYINT UNSIGNED NOT NULL"
                ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;");
            s_ownLevelPersistence = true;
            LOG_INFO("module.coa-playerbots",
                     "BotMgr: companion own-level table coa_bot_own_levels is ready (created if missing).");
        }
        catch (std::exception const& error)
        {
            s_ownLevelPersistence = false;
            LOG_WARN("module.coa-playerbots",
                     "BotMgr: coa_bot_own_levels unavailable ({}); companion level persistence is off for this session.",
                     error.what());
        }
        s_ownLevelTableReady = true;
    }

    bool OwnLevelPersistenceEnabled()
    {
        EnsureOwnLevelTable();
        return s_ownLevelPersistence;
    }
}

void BotMgr::SyncCompanionGroupLevel(Player* bot)
{
    if (!bot || !bot->IsInWorld())
        return;
    if (!bot->GetSession() || !IsBotAccountId(bot->GetSession()->GetAccountId()))
        return;

    // Own levels are persisted in this module's own characters table, so a restart while a
    // companion is synced to a group does not silently keep the borrowed level. Player
    // settings are unavailable on servers that leave EnablePlayerSettings = 0.
    uint32 const botGuid = bot->GetGUID().GetCounter();

    if (!_persistedOwnLevelLoaded.count(botGuid))
    {
        if (OwnLevelPersistenceEnabled())
        {
            try
            {
                if (QueryResult result = CharacterDatabase.Query(Acore::StringFormat(
                        "SELECT level FROM coa_bot_own_levels WHERE guid = {}", botGuid)))
                    _persistedOwnLevel[botGuid] = (*result)[0].Get<uint8>();
            }
            catch (std::exception const& error)
            {
                LOG_WARN("module.coa-playerbots", "BotMgr: could not read coa_bot_own_levels for {}: {}",
                         botGuid, error.what());
            }
        }
        _persistedOwnLevelLoaded.insert(botGuid);
    }
    Group* group = bot->GetGroup();
    auto persistedIt = _persistedOwnLevel.find(botGuid);
    uint8 const persistedOwnLevel = persistedIt != _persistedOwnLevel.end() ? persistedIt->second : 0;

    Player* anchor = nullptr;
    if (group)
    {
        Player* candidate = ObjectAccessor::FindConnectedPlayer(group->GetLeaderGUID());
        if (!candidate || !candidate->GetSession() || candidate->GetSession()->IsBot())
        {
            candidate = nullptr;
            for (Group::MemberSlot const& slot : group->GetMemberSlots())
            {
                if (slot.guid == bot->GetGUID())
                    continue;
                Player* member = ObjectAccessor::FindConnectedPlayer(slot.guid);
                if (member && member->GetSession() && !member->GetSession()->IsBot())
                {
                    candidate = member;
                    break;
                }
            }
        }
        anchor = candidate;
    }

    if (anchor == bot)
        anchor = nullptr;

    auto stored = _companionLevelBeforeGroup.find(botGuid);
    if (!anchor)
    {
        if (stored == _companionLevelBeforeGroup.end() && persistedOwnLevel == 0)
            return;
        uint8 const restore = stored != _companionLevelBeforeGroup.end()
            ? stored->second
            : persistedOwnLevel;
        _companionLevelBeforeGroup.erase(botGuid);
        _persistedOwnLevel.erase(botGuid);
        if (OwnLevelPersistenceEnabled())
        {
            try
            {
                CharacterDatabase.Execute(Acore::StringFormat(
                    "DELETE FROM coa_bot_own_levels WHERE guid = {}", botGuid));
            }
            catch (std::exception const& error)
            {
                LOG_WARN("module.coa-playerbots", "BotMgr: could not clear coa_bot_own_levels for {}: {}",
                         botGuid, error.what());
            }
        }
        if (bot->GetLevel() == restore)
            return;
        bot->SetLevel(restore);
        bot->InitStatsForLevel();
        BotTalentBuilds::ApplyBuildForLevel(bot, restore);
        BotGear::Queue(bot);
        LOG_INFO("module.coa-playerbots", "BotMgr: restored '{}' to its own level {} after leaving the player group.",
                 bot->GetName(), uint32(restore));
        return;
    }

    if (bot->GetMap() && bot->GetMap()->IsBattlegroundOrArena())
        return; // brackets already decide the fight; don't re-level mid-match

    uint8 const target = anchor->GetLevel();
    if (bot->GetLevel() == target)
        return;
    if (stored == _companionLevelBeforeGroup.end())
    {
        _companionLevelBeforeGroup.emplace(botGuid, bot->GetLevel());
        _persistedOwnLevel[botGuid] = bot->GetLevel();
        _persistedOwnLevelLoaded.insert(botGuid);
        if (OwnLevelPersistenceEnabled())
        {
            try
            {
                CharacterDatabase.Execute(Acore::StringFormat(
                    "INSERT INTO coa_bot_own_levels (guid, level) VALUES ({}, {}) ON DUPLICATE KEY UPDATE level = VALUES(level)",
                    botGuid, uint32(bot->GetLevel())));
            }
            catch (std::exception const& error)
            {
                LOG_WARN("module.coa-playerbots", "BotMgr: could not persist coa_bot_own_levels for {}: {}",
                         botGuid, error.what());
            }
        }
    }
    bot->SetLevel(target);
    bot->InitStatsForLevel();
    BotTalentBuilds::ApplyBuildForLevel(bot, target);
    BotGear::Queue(bot);
    LOG_INFO("module.coa-playerbots", "BotMgr: synced companion '{}' to group level {} (leader '{}').",
             bot->GetName(), uint32(target), anchor->GetName());
}

bool BotMgr::BotsEnabled()
{
    static bool enabled = true;
    static uint32 checkedAt = 0;
    uint32 const now = getMSTime();
    if (!checkedAt || getMSTimeDiff(checkedAt, now) >= 10000)
    {
        checkedAt = now ? now : 1;
        enabled = sConfigMgr->GetOption<bool>("CoaBots.Enable", true);
    }
    return enabled;
}

void BotMgr::SpawnBot(ObjectGuid::LowType charLowGuid, ChatHandler* handler, std::function<void(Player*)> onReady)
{
    if (!BotsEnabled())
    {
        if (handler)
            handler->SendSysMessage(BotStrings::Tr("BotMgr: companions are switched off (CoaBots.Enable = 0)."));
        return;
    }

    ObjectGuid playerGuid = ObjectGuid::Create<HighGuid::Player>(charLowGuid);

    // Detached sessions do not pass through WorldSessionMgr's duplicate-login
    // protection. A second Player with this GUID overwrites ObjectAccessor while
    // FindBotPlayer still returns the first: native targeted casts then lose it.
    if (WorldSession* existing = FindBotSession(charLowGuid))
    {
        if (handler) handler->PSendSysMessage(BotStrings::Tr("BotMgr: guid {} is already logged in; reusing its companion session."), charLowGuid);
        if (onReady) onReady(existing->GetPlayer());
        return;
    }
    if (auto pending = _pendingBotLogins.find(charLowGuid); pending != _pendingBotLogins.end())
    {
        if (onReady) pending->second.push_back(std::move(onReady));
        if (handler) handler->PSendSysMessage(BotStrings::Tr("BotMgr: login for guid {} is already pending."), charLowGuid);
        return;
    }
    uint32 const benchmarkCap = sConfigMgr->GetOption<uint32>("CoaBots.Benchmark.MaxOnline", 0);
    if (benchmarkCap && _botSessions.size() >= benchmarkCap)
    {
        if (handler) handler->SendSysMessage(BotStrings::Tr("Benchmark population cap reached"));
        return;
    }
    if (ObjectAccessor::FindPlayer(playerGuid))
    {
        if (handler) handler->PSendSysMessage(BotStrings::Tr("BotMgr: guid {} is already online outside the companion manager."), charLowGuid);
        return;
    }

    uint32 accountId = sCharacterCache->GetCharacterAccountIdByGuid(playerGuid);
    if (!accountId)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no character with guid {} found in the character cache."), charLowGuid);
        return;
    }

    // Structural class guard, not a configuration promise: the exclusion list can change after the
    // roster was built (the class16 clean-up runs after the exclusion was switched on), and every
    // spawn path -- `.botcmd spawnbot`, the offline branch of `freshen`, invite helpers, dungeon and
    // battleground fill -- funnels through this method. Refusing here means an excluded class can
    // never be driven as a companion, whichever caller asked for it.
    uint8 spawnClass = 0;
    if (CharacterCacheEntry const* entry = sCharacterCache->GetCharacterCacheByGuid(playerGuid))
        spawnClass = entry->Class;
    else if (QueryResult classRow = CharacterDatabase.Query("SELECT class FROM characters WHERE guid = {}", charLowGuid))
        spawnClass = classRow->Fetch()[0].Get<uint8>();

    if (spawnClass && BotSpawn::IsClassExcluded(spawnClass))
    {
        LOG_INFO("module.coa-playerbots",
            "BotMgr: refused to spawn character {} as a companion: class {} is excluded from the companion pool.",
            charLowGuid, uint32(spawnClass));
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: character guid {} is class {}, which is excluded from the companion "
                                     "pool; refusing to spawn it."), charLowGuid, uint32(spawnClass));
        return;
    }

    // Structural guard, not a configuration promise: every spawn path funnels through this
    // method, so a character is only ever driven as a companion when its account is explicitly
    // registered as a companion account. A real player's account that happens to match the
    // configured name prefix is therefore rejected here, not merely "not selected by default".
    if (!BotMgr::IsBotAccountId(accountId))
    {
        LOG_ERROR("module.coa-playerbots",
            "[botguard] refused to spawn character {} (account {}) as a companion: the account is not a registered "
            "companion account.", charLowGuid, accountId);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: character guid {} belongs to account {}, which is not a registered companion "
                "account; refusing to drive it as a bot."), charLowGuid, accountId);
        return;
    }

    // Belt and braces: a registered companion account must never have a real client logged in
    // while a bot session is created for it.
    if (WorldSession* liveSession = sWorldSessionMgr->FindSession(accountId))
    {
        LOG_ERROR("module.coa-playerbots",
            "[botguard] refused to spawn character {} (account {}): the account already has a live client session.",
            charLowGuid, accountId);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: account {} already has a live client session; refusing to spawn character "
                "{} as a companion."), accountId, charLowGuid);
        return;
    }

    if (!BotSpawn::PrepareNameForLogin(charLowGuid, accountId))
    {
        LOG_ERROR("module.coa-playerbots", "BotMgr: could not prepare a valid login name for guid {} account {}", charLowGuid, accountId);
        return;
    }

    // Real WorldSession, real Player, but a null socket instead of a real
    // client connection 閳?this is the core mechanism proven in pilot/. No
    // bot-aware constructor flag: CoA's WorldSession constructor is used
    // exactly as-is (see mod-coa-playerbots' core-diff-analysis.md for why
    // playerbots-fork's own constructor adds one and why this project
    // deliberately doesn't, yet).
    //
    // The last argument marks the session as a companion's. The core and the CoA modules key a lot of
    // per-client work off it - the client-side view refresh of Destiny Weaver (which otherwise walks every
    // player of the map for every creature update while any bot group changes), the account roster query
    // and collection state sent at login, the Welcome Warchest, the Path to Ascension and item-recovery
    // trackers, the stricter walkable-terrain filter in PathGenerator - none of which a companion has a client
    // for. Setting CoaBots.MarkSessionsAsBots = 0 restores the previous behaviour.
    bool const markAsBot = sConfigMgr->GetOption<bool>("CoaBots.MarkSessionsAsBots", true);
    WorldSession* botSession = new WorldSession(accountId, "", 0x0, nullptr, SEC_PLAYER,
        EXPANSION_WRATH_OF_THE_LICH_KING, time_t(0), sWorld->GetDefaultDbcLocale(), 0, false, false, 0, markAsBot);

    std::shared_ptr<LoginQueryHolder> holder = std::make_shared<LoginQueryHolder>(accountId, playerGuid);
    if (!holder->Initialize())
    {
        LOG_ERROR("module.coa-playerbots", "BotMgr: LoginQueryHolder::Initialize() failed for guid {}", charLowGuid);
        delete botSession;
        return;
    }

    _botSessions.push_back(botSession);
    _botSessionByLowGuid[charLowGuid] = botSession;
    auto& callbacks = _pendingBotLogins[charLowGuid];
    if (onReady) callbacks.push_back(std::move(onReady));

    // Deliberately sWorld->AddQueryHolderCallback, not botSession->AddQueryHolderCallback:
    // a detached, null-socket session is never registered with WorldSessionMgr, so its own
    // (private, World-friend-only) ProcessQueryCallbacks() never gets driven by anything.
    // World::ProcessQueryCallbacks() runs unconditionally every tick regardless of session
    // registration, so callbacks queued on the World-level processor still complete. See
    // pilot/README.md for the full story of how this was found.
    sWorld->AddQueryHolderCallback(CharacterDatabase.DelayQueryHolder(holder)).AfterComplete(
        [this, botSession, charLowGuid](SQLQueryHolderBase const& completedHolder)
        {
            botSession->HandlePlayerLoginFromDB(static_cast<LoginQueryHolder const&>(completedHolder));
            auto callbacks = std::move(_pendingBotLogins[charLowGuid]);
            _pendingBotLogins.erase(charLowGuid);

            if (Player* bot = botSession->GetPlayer())
            {
                // Companions are ordinary player units: keep them clickable/targetable for real
                // players (CoaBots.Companions.PlayerSelectable). Never leave a stale not-selectable flag.
                if (sConfigMgr->GetOption<bool>("CoaBots.Companions.PlayerSelectable", true))
                    bot->RemoveFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_NOT_SELECTABLE);
                ClampBotLevel(bot);
                _botOnlineSince[charLowGuid] = time(nullptr);
                LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' ({}) logged in successfully.",
                    bot->GetName(), bot->GetGUID().ToString());

                // Ensure all newly spawned bots relocate to appropriate zones (fixes bots clustering at spawn points).
                // This is called for all spawn paths; if onReady also relocates (e.g., ApplyFreshBotSetup),
                // calling it twice is safe and idempotent.
                bool const readback = sConfigMgr->GetOption<bool>("CoaBots.Benchmark.SuspendOnLogin", false);
                if (readback)
                {
                    bot->SetGameMaster(true);
                    bot->SetGMVisible(false);
                    BotAI::SetSuspended(bot->GetGUID(), true);
                }
                else if (!sConfigMgr->GetOption<bool>("CoaBots.Benchmark.PreserveLoginPosition", false)
                    && !IsProtectedBot(bot))
                    BotZoneProgression::RelocateBot(bot, true /*force initial relocation*/);

                for (auto& onReady : callbacks)
                    if (onReady) onReady(bot);
            }
            else
            {
                LOG_ERROR("module.coa-playerbots", "BotMgr: bot login failed for guid {} account {}, Player is null after HandlePlayerLoginFromDB.", charLowGuid, botSession->GetAccountId());
            }
        });

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: login query issued for guid {}, watch the server log for the result."), charLowGuid);
}

namespace
{
    // Confirmed live (2026-09-27): a bot standing right next to its leader -- same map, same
    // instance, a few yards apart -- still got hard-teleported on every invite accept and every
    // follow-across-maps tick, exactly the "poltergeist" symptom the wall-clip investigation
    // traced back to a bad landing spot. A real player who's already there just walks over; only
    // a genuinely different map/instance (can't walk there at all) or a real gap on the same map
    // (fell behind, needs more than a plain MoveFollow tick to close) justifies a teleport.
    constexpr float LEADER_TELEPORT_DISTANCE_YD = 100.0f;

    bool NeedsTeleportToLeader(Player const* bot, Player const* leader)
    {
        if (bot->GetMapId() != leader->GetMapId() || bot->GetInstanceId() != leader->GetInstanceId())
            return true; // different map/instance: no walkable route exists at all, must teleport

        // Inside one dungeon instance the leader is reachable on foot, however far ahead: a player who died and came back at the
        // start runs to the group, and so does a bot.
        if (Map const* map = bot->GetMap(); map && (map->IsDungeon() || map->IsRaid()))
            return false;

        return bot->GetDistance(leader) > LEADER_TELEPORT_DISTANCE_YD;
    }
}

void BotMgr::DoAcceptInvite(WorldSession* session)
{
    // HandleGroupAcceptOpcode only does recvData.read_skip<uint32>() before the real logic
    // (RemoveInvite, validation, Create-if-new, AddMember, BroadcastGroupUpdate) 閳?calling it
    // directly with a minimal padding packet reuses that real logic verbatim instead of
    // duplicating it by hand. Same trick pilot/ already used for login.
    WorldPacket fakePacket;
    fakePacket << uint32(0);
    session->HandleGroupAcceptOpcode(fakePacket);

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: DoAcceptInvite: session has no Player after HandleGroupAcceptOpcode.");
        return;
    }

    Group* group = bot->GetGroup();
    if (!group)
    {
        LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: DoAcceptInvite: bot '{}' has no group after HandleGroupAcceptOpcode -- AddMember must have failed or returned early.", bot->GetName());
        return;
    }

    // The companion joined a real player's party: from here on it is only recycled after the
    // party-leave delay, not the moment the party ends.
    MarkBotPoolSource(bot, BotPoolSource::Player);

    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' is now in a group, leader guid {}.", bot->GetName(), group->GetLeaderGUID().ToString());

    if (Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID()))
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: resolved leader '{}' (in world: {}).", leader->GetName(), leader->IsInWorld());
        // This fork intentionally allows cross-faction grouping (AllowTwoSide.Interaction.Group=1),
        // so a bot can accept an invite from the opposite team. Do not block it -- just leave a
        // breadcrumb, since "why did a Horde bot join an Alliance group" is a recurring question.
        if (leader != bot && leader->GetTeamId() != bot->GetTeamId())
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                "cross-faction invite accepted: bot '{}' (team {}) <- player '{}' (team {}).",
                bot->GetName(), uint32(bot->GetTeamId()), leader->GetName(), uint32(leader->GetTeamId()));
        }
        if (leader != bot && NeedsTeleportToLeader(bot, leader))
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: teleporting bot '{}' to group leader '{}'.",
                bot->GetName(), leader->GetName());
            bot->TeleportTo(leader->GetWorldLocation());

            // Don't fire the ack here -- see FinishPendingTeleport's comment in the
            // header for why doing it in the same tick as TeleportTo() crashes.
            _pendingTeleportAck.push_back(session);
        }
        // Already close enough on the same map: no teleport needed at all -- the bot's normal
        // ResumeFollowingLeader tick (BotAI.cpp) picks up the freshly-joined group and MoveFollows
        // the leader like any other out-of-combat bot, walking over instead of popping in place.
    }
    else
    {
        LOG_ERROR("module.coa-playerbots", "BotMgr: DoAcceptInvite: ObjectAccessor::FindPlayer could not resolve leader guid {}.",
            group->GetLeaderGUID().ToString());
    }
}

void BotMgr::EnsureBotBankRights(Player* bot, Guild* guild)
{
    if (!guild || !bot)
        return;

    guild->EnsureFirstBankTab();
    guild->EnsureRankBankRights(bot->GetRank(),
        GUILD_BANK_RIGHT_DEPOSIT_ITEM | GUILD_BANK_RIGHT_VIEW_TAB,
        50,
        50 * GOLD);
}

void BotMgr::DoAcceptGuildInvite(WorldSession* session)
{
    Player* bot = session->GetPlayer();
    if (!bot)
    {
        LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: DoAcceptGuildInvite: session has no Player.");
        return;
    }

    uint32 invitedGuildId = bot->GetGuildIdInvited();
    if (!invitedGuildId)
    {
        LOG_WARN(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: DoAcceptGuildInvite: bot '{}' has no pending guild invite.", bot->GetName());
        return;
    }

    WorldPacket packet(CMSG_GUILD_ACCEPT, 0);
    WorldPackets::Guild::AcceptGuildInvite acceptPacket(std::move(packet));
    session->HandleGuildAcceptOpcode(acceptPacket);

    // If accept failed (e.g. guild disbanded, cross-faction disallowed), clear the invite
    // so the auto-accept loop doesn't spin forever.
    if (bot->GetGuildIdInvited() == invitedGuildId && !bot->GetGuildId())
    {
        LOG_WARN(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: DoAcceptGuildInvite: failed to join guild {} for bot '{}', clearing invite.",
            invitedGuildId, bot->GetName());
        bot->SetGuildIdInvited(0);
    }
    else
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' successfully joined guild '{}' (id {}).",
            bot->GetName(), bot->GetGuildName(), bot->GetGuildId());
        if (Guild* guild = bot->GetGuild())
            EnsureBotBankRights(bot, guild);
    }
}

void BotMgr::FinishPendingTeleport(WorldSession* session)
{
    Player* bot = session->GetPlayer();
    if (!bot)
        return;

    // HandleMoveWorldportAck() already has a no-packet "for server-side calls"
    // overload; the near case needs a minimal packed-guid packet built the same
    // way as every other "call the real handler directly" trick this module uses.
    if (bot->IsBeingTeleportedNear())
    {
        WorldPacket ackPacket;
        ackPacket << bot->GetGUID().WriteAsPacked();
        ackPacket << uint32(0); // flags, unused by the handler
        ackPacket << uint32(0); // time, unused by the handler
        session->HandleMoveTeleportAck(ackPacket);
    }
    else if (bot->IsBeingTeleportedFar())
    {
        session->HandleMoveWorldportAck();
    }
    else
    {
        // Not (or no longer) mid-teleport -- nothing to finish.
        return;
    }

    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: finished pending teleport for bot '{}'.", bot->GetName());

    // Bots have no client to simulate gravity or emit falling/landing packets.
    // Snap the bot's Z to walkable terrain/water surface and broadcast the corrected position
    // to nearby observing clients so the bot doesn't render frozen/floating mid-air.
    if (!bot->CanFly())
    {
        float z = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(bot->GetPositionX(), bot->GetPositionY(), z);
        bot->UpdatePosition(bot->GetPositionX(), bot->GetPositionY(), z, bot->GetOrientation());
    }

    // A landing resets manual ownership. A Follow/Stay armed on the map the bot came from, or in
    // the life before a death, must not survive the summon: before this, a Stay-armed bot was
    // teleported to its commander and then simply stood there, because BotAI::ResumeFollowingLeader
    // cancelled -- on the very next tick -- the follow this landing had just issued.
    BotAI::ClearManualTakeover(bot->GetGUID(), "summoned to its commander");

    // Start following only once the teleport has actually landed -- doing this
    // before the ack would give MoveFollow a stale/pre-teleport position to work from.
    if (Group* group = bot->GetGroup())
    {
        if (Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID()))
        {
            if (leader != bot && BotFollowGuards::IsFollowableTarget(leader->IsInWorld(), leader->IsAlive(), leader->GetMapId(), bot->GetMapId()))
                BotMovement::Follow(bot, MoveOwner::Travel, leader, BotAI::ComputeFollowDistance(bot), BotAI::ComputeFollowAngle(bot));
        }
    }
}

void BotMgr::TryReturnGhostToCorpseMap(WorldSession* session)
{
    Player* bot = session->GetPlayer();
    if (!bot || CoaTraining::Owns(bot->GetGUID()) || !bot->IsInWorld() || bot->IsAlive())
        return;

    if (bot->IsBeingTeleportedNear() || bot->IsBeingTeleportedFar())
        return;

    // BG ghosts are meant to stay at the graveyard they were sent to -- see
    // BotAI::UpdateDeathHandling's comment on why corpse-running is deliberately skipped there.
    if (!bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) || bot->InBattleground())
        return;

    Corpse* corpse = bot->GetCorpse();
    if (!corpse || corpse->GetMapId() == bot->GetMapId())
        return;

    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: ghost '{}' is on map {} but its corpse is on map {} -- teleporting to the corpse's map.",
        bot->GetName(), bot->GetMapId(), corpse->GetMapId());

    bot->TeleportTo(corpse->GetMapId(), corpse->GetPositionX(), corpse->GetPositionY(), corpse->GetPositionZ(), bot->GetOrientation());
    _pendingTeleportAck.push_back(session);
}

void BotMgr::QueueTeleportAck(WorldSession* session)
{
    _pendingTeleportAck.push_back(session);
}

void BotMgr::QueueBotGroupLeave(ObjectGuid botGuid)
{
    if (!botGuid)
        return;
    // A dungeon-finder sweep can ask for the same companion on every tick until its removal has
    // actually gone through (the LFG group script may refuse while it is still mid-teleport), so a
    // guid already queued must not be queued twice.
    if (std::find(_pendingGroupLeaves.begin(), _pendingGroupLeaves.end(), botGuid) != _pendingGroupLeaves.end())
        return;
    _pendingGroupLeaves.push_back(botGuid);
}

// A party nobody drives any more: every member is a companion, so no real player is left to
// command it. Such a party is a leftover of a session that ended without the release path running
// (or of something that grouped companions together), and it must not keep the bot out of the
// invitation pool -- otherwise a long-running realm slowly groups every bot and no player can
// invite anyone ("no free tank/healer/dps bot of your faction is online" for every role).
bool BotMgr::IsStaleBotOnlyParty(Group* group) const
{
    if (!group || group->isLFGGroup())
        return false; // LFG owns its own lifecycle; ReleaseBotToPool leaves those alone too

    for (GroupReference const* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        if (Player* member = itr->GetSource())
            if (!IsBotPlayer(member))
                return false; // a real player still drives it

    return true;
}

void BotMgr::ReleaseStaleBotOnlyParty(Player* bot)
{
    if (!bot)
        return;

    Group* group = bot->GetGroup();
    if (!IsStaleBotOnlyParty(group))
        return;

    LOG_INFO("module.coa-playerbots", "BotMgr: '{}' sat in a stale party of companions only; releasing it back to the available pool.", bot->GetName());
    bot->RemoveFromGroup(GROUP_REMOVEMETHOD_LEAVE);
    if (bot->GetGroup())
        return; // could not leave (raid bookkeeping refused); leave it where it is

    ReleaseBotToPool(bot, "stale bot-only party");
}

// ---------------------------------------------------------------------------------------------
// Companion recycling pool -- see the block comment in BotMgr.h for the two cases and why they
// are handled at different times.
// ---------------------------------------------------------------------------------------------

bool BotMgr::PoolRecyclingEnabled()
{
    // Same key ReleaseBotToPool checks: 0 stops both the release itself and every clock above it.
    return sConfigMgr->GetOption<bool>("CoaBots.Pool.ReleaseOnPartyEnd", true);
}

void BotMgr::MarkBotPoolSource(Player* bot, BotPoolSource source)
{
    if (!bot || !IsBotPlayer(bot) || source == BotPoolSource::None)
        return;

    ObjectGuid::LowType const lowGuid = bot->GetGUID().GetCounter();
    BotPoolSource& current = _poolSource[lowGuid];
    if (current == BotPoolSource::Fill && source == BotPoolSource::Player)
        return; // a queue filler stays one: it leaves with the run it was raised for

    current = source;

    // A companion that is back in a group must not be recycled by a clock from its last party.
    ForgetPoolClock(bot->GetGUID());
}

BotMgr::BotPoolSource BotMgr::GetBotPoolSource(Player* bot) const
{
    if (!bot)
        return BotPoolSource::None;

    auto itr = _poolSource.find(bot->GetGUID().GetCounter());
    return itr == _poolSource.end() ? BotPoolSource::None : itr->second;
}

void BotMgr::NoteBotLeftGroup(ObjectGuid botGuid)
{
    if (!botGuid || !PoolRecyclingEnabled())
        return;
    if (std::find(_pendingPoolChecks.begin(), _pendingPoolChecks.end(), botGuid) != _pendingPoolChecks.end())
        return;
    _pendingPoolChecks.push_back(botGuid);
}

void BotMgr::NotifyBotLeftBattleground(Player* bot)
{
    if (!bot || !IsBotPlayer(bot) || !PoolRecyclingEnabled())
        return;

    // Still grouped with a real player: it leaves with that player through the normal party path
    // (and gets the party-leave delay there), not through the battleground's own removal hook.
    if (bot->GetGroup())
        return;

    if (GetBotPoolSource(bot) == BotPoolSource::Fill)
        ReleaseBotToPool(bot, "battleground over");
    else
        NoteBotLeftGroup(bot->GetGUID());
}

bool BotMgr::IsLfgFillGroupOver(Group* group) const
{
    if (!group || !group->isLFGGroup())
        return false;

    lfg::LfgState state = sLFGMgr->GetState(group->GetGUID());
    if (state == lfg::LFG_STATE_FINISHED_DUNGEON)
        return true; // the run is complete; the group itself is only waiting to be dissolved

    // Fallback for a run whose last boss never fired FinishDungeon: once no real player is left in
    // the group, nothing drives it any more and its companions may leave.
    return state == lfg::LFG_STATE_DUNGEON && !HasRealPlayerMember(group);
}

void BotMgr::ForgetPoolClock(ObjectGuid botGuid)
{
    _grouplessSince.erase(botGuid.GetCounter());
    _pendingPoolChecks.erase(std::remove(_pendingPoolChecks.begin(), _pendingPoolChecks.end(), botGuid), _pendingPoolChecks.end());
}

void BotMgr::StripPoolEntry(ObjectGuid::LowType charLowGuid)
{
    _poolSource.erase(charLowGuid);
    ForgetPoolClock(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
}

void BotMgr::UpdatePoolRecycling(uint32 diff)
{
    if (!PoolRecyclingEnabled())
    {
        _pendingPoolChecks.clear();
        _grouplessSince.clear();
        return;
    }

    // Re-read the delay about once a minute: the config manager warns on every lookup of a key an
    // older config file lacks, and the value may be tuned without a restart.
    _poolDelayTimer += diff;
    if (!_poolDelayMs || _poolDelayTimer >= 60000)
    {
        _poolDelayMs = sConfigMgr->GetOption<uint32>("CoaBots.Pool.PartyLeaveDelaySeconds", 600) * 1000;
        _poolDelayTimer = 0;
    }

    // Turn the leave hints into a clock, but only once the group pointer is really clear:
    // OnRemoveMember and OnDisband fire before Group::RemoveMember has cleared it.
    if (!_pendingPoolChecks.empty())
    {
        std::vector<ObjectGuid> checks;
        checks.swap(_pendingPoolChecks);
        for (ObjectGuid botGuid : checks)
        {
            Player* bot = FindBotPlayer(botGuid.GetCounter());
            if (!bot || bot->GetGroup() || GetBotPoolSource(bot) != BotPoolSource::Player)
                continue;

            ObjectGuid::LowType const lowGuid = botGuid.GetCounter();
            if (_grouplessSince.count(lowGuid))
                continue;

            _grouplessSince[lowGuid] = time(nullptr);
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                "BotMgr: bot '{}' ended a player's party; it returns to the pool in {} s unless re-invited.",
                bot->GetName(), _poolDelayMs / 1000);
        }
    }

    if (_grouplessSince.empty())
        return;

    time_t const now = time(nullptr);
    for (auto itr = _grouplessSince.begin(); itr != _grouplessSince.end(); )
    {
        Player* bot = FindBotPlayer(itr->first);
        if (!bot || bot->GetGroup() || GetBotPoolSource(bot) != BotPoolSource::Player)
        {
            itr = _grouplessSince.erase(itr); // gone, or a player took it back
            continue;
        }
        if (now - itr->second < time_t(_poolDelayMs / 1000))
        {
            ++itr;
            continue;
        }

        itr = _grouplessSince.erase(itr);
        ReleaseBotToPool(bot, "party-leave delay elapsed");
    }
}

void BotMgr::ReleaseBotToPool(Player* bot, char const* reason)
{
    if (!bot || !bot->IsInWorld())
        return;

    // Kill-switch for live bisection: 0 turns party-end releases off without touching group
    // handling itself, so a group-update/release storm can be isolated in one restart.
    if (!sConfigMgr->GetOption<bool>("CoaBots.Pool.ReleaseOnPartyEnd", true))
        return;

    // Only a companion is ever handed back to the pool. A real player queued here by mistake must
    // not be teleported home or dropped from the party registries.
    if (!IsBotPlayer(bot))
        return;

    // An LFG group owns its own teleport and reshuffles its members while a dungeon is formed or
    // left. Releasing a companion underneath it desynchronised the group (live: a party of one
    // player plus companions froze the client on "join party"/Manastorm). A finished run is not
    // that case: that group only waits to be dissolved, and its companions are exactly what this
    // function hands back (the caller removes them from the group first).
    if (Group* lfgGroup = bot->GetGroup())
        if (lfgGroup->isLFGGroup() && sLFGMgr->GetState(lfgGroup->GetGUID()) != lfg::LFG_STATE_FINISHED_DUNGEON)
            return;

    ObjectGuid const guid = bot->GetGUID();

    // Drop everything the party owned on this bot's behalf: its encounter slot, its standing in a
    // party roster and the world reservations that keep a hub or a spot in a dungeon to itself.
    WorldEncounterDirector::ForgetBot(guid);
    WorldParties::Forget(guid);
    WorldReservations::ReleaseAll(guid);
    WorldBrain::Forget(guid);

    bot->SetGroupInvite(nullptr);

    Map const* map = bot->GetMap();
    if (map && map->IsDungeon())
    {
        // A bot still inside an instance has no open-world work to return to, so it is moved to its
        // homebind. It waits for the map change when it is busy, and the next tick tries again.
        if (bot->IsAlive() && !bot->IsInCombat() && !bot->IsBeingTeleported() && bot->m_homebindMapId)
        {
            bot->TeleportTo(bot->m_homebindMapId, bot->m_homebindX, bot->m_homebindY, bot->m_homebindZ, bot->GetOrientation());
            QueueTeleportAck(bot->GetSession());
        }
    }
    else if (bot->IsAlive() && !bot->IsInCombat())
        BotZoneProgression::RelocateBot(bot, false);

    // A companion parked in the pool is still a live Player that any later SaveToDB would persist,
    // so give it the same sweep as a despawn while its auras are cheap to drop.
    StripStormbringerResidualAuras(bot);

    LOG_INFO("module.coa-playerbots", "BotMgr: '{}' returned to the available pool ({}).", bot->GetName(), reason);
}

Player* BotMgr::FindBotPlayer(ObjectGuid::LowType charLowGuid) const
{
    WorldSession* session = FindBotSession(charLowGuid);
    return session ? session->GetPlayer() : nullptr;
}

bool BotMgr::IsProtectedBot(ObjectGuid::LowType charLowGuid) const
{
    if (!charLowGuid)
        return true;

    BotProtectionPolicy::ProtectionFacts facts;

    ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(charLowGuid);
    if (Player* onlineBot = FindBotPlayer(charLowGuid))
    {
        facts.inGuild = onlineBot->GetGuildId() != 0;
        facts.hasGuildInvite = onlineBot->GetGuildIdInvited() != 0;
        facts.inOnlineGroupOrRaid = onlineBot->GetGroup() != nullptr;
    }

    facts.hasActiveOrder = (_guildGatherOrders.find(guid) != _guildGatherOrders.end())
        || (_craftOrders.find(guid) != _craftOrders.end())
        || (!BotEconomy::GoldOrderTask(const_cast<Player*>(FindBotPlayer(charLowGuid))).empty());

    if (BotProtectionPolicy::IsProtected(facts))
        return true;

    if (QueryResult guildRes = CharacterDatabase.Query("SELECT 1 FROM guild_member WHERE guid = {} LIMIT 1", charLowGuid))
        facts.inGuild = true;

    if (!facts.inGuild)
    {
        if (QueryResult groupRes = CharacterDatabase.Query("SELECT 1 FROM group_member WHERE memberGuid = {} LIMIT 1", charLowGuid))
            facts.inPersistedGroupOrRaid = true;
    }

    if (!facts.inGuild && !facts.inPersistedGroupOrRaid)
    {
        if (QueryResult friendRes = CharacterDatabase.Query(
            "SELECT DISTINCT c.account FROM character_social cs "
            "JOIN characters c ON c.guid = cs.guid "
            "WHERE cs.friend = {} AND (cs.flags & 1) <> 0", charLowGuid))
        {
            std::string accountPrefix = sConfigMgr->GetOption<std::string>("CoaBots.RandomSpawn.AccountPrefix", "CoaBotHost");
            do
            {
                // Only an account registered as a companion account is "one of ours". Any other
                // account on a bot's friend list belongs to a real player, which protects the
                // bot from relocation -- no login-database name matching is involved.
                if (!BotMgr::IsBotAccountId((*friendRes)[0].Get<uint32>()))
                {
                    facts.hasIncomingPlayerFriend = true;
                    break;
                }
            } while (friendRes->NextRow());
        }
    }

    return BotProtectionPolicy::IsProtected(facts);
}

bool BotMgr::IsProtectedBot(Player const* bot) const
{
    if (!bot)
        return true;
    return IsProtectedBot(bot->GetGUID().GetCounter());
}

ObjectGuid::LowType BotMgr::FindEligibleOfflineBot(TeamId team, uint8 minLevel, uint8 maxLevel,
    std::unordered_set<ObjectGuid::LowType> const& excludedGuids) const
{
    std::vector<uint32> const accountIds = GetRegisteredBotAccountIds();
    if (accountIds.empty())
        return 0;

    std::ostringstream accountIdList;
    for (uint32 accountId : accountIds)
        accountIdList << accountId << ",";
    std::string idList = accountIdList.str();
    idList.pop_back();

    std::string query = Acore::StringFormat(
        "SELECT guid, race, level FROM characters c WHERE c.account IN ({}) AND c.level BETWEEN {} AND {} "
        "AND NOT EXISTS (SELECT 1 FROM guild_member gm WHERE gm.guid = c.guid) "
        "AND NOT EXISTS (SELECT 1 FROM group_member grm WHERE grm.memberGuid = c.guid)",
        idList, uint32(minLevel), uint32(maxLevel));

    // A class excluded from the pool must never be pulled back in by the login planner either.
    std::string const excludedClassesSql = BotClassPool::ToSqlList(BotClassPool::Merge(
        sConfigMgr->GetOption<std::string>("AiPlayerbot.ExcludedBotClasses", ""),
        sConfigMgr->GetOption<std::string>("CoaBots.ExcludedBotClasses", "")));
    if (!excludedClassesSql.empty())
        query += Acore::StringFormat(" AND c.class NOT IN ({})", excludedClassesSql);
    QueryResult chars = CharacterDatabase.Query(query);
    if (!chars)
        return 0;

    std::vector<ObjectGuid::LowType> candidates;
    do
    {
        Field* fields = chars->Fetch();
        ObjectGuid::LowType guid = fields[0].Get<uint32>();
        uint8 race = fields[1].Get<uint8>();

        if (team != TEAM_NEUTRAL && Player::TeamIdForRace(race) != team)
            continue;

        if (race > 11 && CustomRacesOff())
            continue;

        if (excludedGuids.count(guid) || FindBotSession(guid))
            continue;

        if (IsProtectedBot(guid))
            continue;

        candidates.push_back(guid);
    } while (chars->NextRow());

    if (candidates.empty())
        return 0;

    return candidates[urand(0, uint32(candidates.size()) - 1)];
}

std::vector<Player*> BotMgr::GetOnlineBots() const
{
    std::vector<Player*> bots;
    bots.reserve(_botSessions.size());
    for (WorldSession* session : _botSessions)
        if (Player* bot = session->GetPlayer())
            bots.push_back(bot);
    return bots;
}

void BotMgr::ClearStaleBattlegroundMark(WorldSession* session)
{
    Player* bot = session ? session->GetPlayer() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->InBattleground())
        return;

    // GetBattleground() resolves the id through BattlegroundMgr, so null here means the instance is
    // already gone and the id is a leftover, not a live match.
    if (bot->GetBattleground())
        return;

    bot->SetBattlegroundId(0, BATTLEGROUND_TYPE_NONE, PLAYER_MAX_BATTLEGROUND_QUEUES, false, false, TEAM_NEUTRAL);
    BotBattlegroundAI::Forget(bot->GetGUID());
    BotMovement::ForceStopOwner(bot, MoveOwner::Battleground);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
        "BotMgr: cleared a battleground mark on '{}' whose instance no longer exists.", bot->GetName());
}

void BotMgr::TryFollowLeaderAcrossMaps(WorldSession* session)
{
    Player* bot = session->GetPlayer();
    if (!bot || CoaTraining::Owns(bot->GetGUID()) || !bot->IsInWorld())
        return;

    // Already mid-teleport (this tick's own queue below, or something else entirely) --
    // let FinishPendingTeleport settle it first rather than stacking a second request.
    if (bot->IsBeingTeleportedNear() || bot->IsBeingTeleportedFar())
        return;

    // A ghost runs back to its corpse (and TryReturnGhostToCorpseMap covers a corpse on another map); pulling it
    // to the leader would cancel that run every time the group moved on, and it would never get there.
    if (!bot->IsAlive())
        return;

    Group* group = bot->GetGroup();
    if (!group)
        return;

    Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
    if (!leader || leader == bot || !leader->IsInWorld())
        return;

    // A leader who is dead or running back as a ghost is not followed across maps: the ghost is at the graveyard, the group stays where it fell.
    if (!leader->IsAlive() || leader->HasPlayerFlag(PLAYER_FLAGS_GHOST))
        return;

    // Inside the same live battleground the battleground AI plays the bot (BotBattlegroundAI), so this must not fight it. The check has to be
    // "both really in that one battleground": a one-sided InBattleground() also fired for a mark whose instance was already gone
    // (ClearStaleBattlegroundMark covers that), which parked the teleport forever.
    Battleground* botBattleground = bot->GetBattleground();
    if (botBattleground && botBattleground == leader->GetBattleground())
        return;

    if (!NeedsTeleportToLeader(bot, leader))
        return; // same map, close enough -- ResumeFollowingLeader's plain MoveFollow closes this

    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: leader '{}' is on map {} (instance {}), bot '{}' is on map {} (instance {}), {:.0f}yd away -- teleporting bot to leader.",
        leader->GetName(), leader->GetMapId(), leader->GetInstanceId(), bot->GetName(), bot->GetMapId(), bot->GetInstanceId(),
        bot->GetMapId() == leader->GetMapId() && bot->GetInstanceId() == leader->GetInstanceId() ? bot->GetDistance(leader) : 0.0f);

    bot->TeleportTo(leader->GetWorldLocation());
    _pendingTeleportAck.push_back(session);
}

void BotMgr::AcceptInvite(ObjectGuid::LowType charLowGuid, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {} (spawn it first)."), charLowGuid);
        return;
    }

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet (login still pending?)."), charLowGuid);
        return;
    }

    if (!bot->GetGroupInvite())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' has no pending group invite -- invite it first from a real client."), bot->GetName());
        return;
    }

    DoAcceptInvite(session);

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: accept-invite issued for bot '{}', check .group list to confirm."), bot->GetName());
}

void BotMgr::AcceptGuildInvite(ObjectGuid::LowType charLowGuid, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {} (spawn it first)."), charLowGuid);
        return;
    }

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet (login still pending?)."), charLowGuid);
        return;
    }

    if (bot->GetGuildId() != 0)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is already in a guild (id {}, '{}')."),
                bot->GetName(), bot->GetGuildId(), bot->GetGuildName());
        return;
    }

    if (!bot->GetGuildIdInvited())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' has no pending guild invite -- invite it first."), bot->GetName());
        return;
    }

    DoAcceptGuildInvite(session);

    if (handler)
    {
        if (bot->GetGuildId() != 0)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: accept-guild-invite succeeded for bot '{}', joined guild '{}' (id {})."),
                bot->GetName(), bot->GetGuildName(), bot->GetGuildId());
        else
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: accept-guild-invite failed for bot '{}'."), bot->GetName());
    }
}

void BotMgr::GuildInvite(ObjectGuid::LowType charLowGuid, std::string const& targetName, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {} (spawn it first)."), charLowGuid);
        return;
    }

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet (login still pending?)."), charLowGuid);
        return;
    }

    Guild* guild = bot->GetGuild();
    if (!guild)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is not in a guild."), bot->GetName());
        return;
    }

    guild->HandleInviteMember(session, targetName);

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: guild invite for '{}' issued by '{}' (guild '{}')."),
            targetName, bot->GetName(), guild->GetName());
}

void BotMgr::GuildCreate(ObjectGuid::LowType charLowGuid, std::string const& guildName, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {} (spawn it first)."), charLowGuid);
        return;
    }

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet."), charLowGuid);
        return;
    }

    if (bot->GetGuildId())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is already in guild '{}' (id {})."),
                bot->GetName(), bot->GetGuildName(), bot->GetGuildId());
        return;
    }

    if (guildName.empty())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guild name cannot be empty."));
        return;
    }

    if (sGuildMgr->GetGuildByName(guildName))
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guild with name '{}' already exists."), guildName);
        return;
    }

    Guild* guild = new Guild;
    if (!guild->Create(bot, guildName))
    {
        delete guild;
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: failed to create guild '{}' for bot '{}'."), guildName, bot->GetName());
        return;
    }

    sGuildMgr->AddGuild(guild);
    EnsureBotBankRights(bot, guild);

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' created guild '{}' (id {})."),
            bot->GetName(), guild->GetName(), guild->GetId());
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' created guild '{}' (id {}).",
        bot->GetName(), guild->GetName(), guild->GetId());
}

uint32 BotMgr::GuildDepositItem(ObjectGuid::LowType charLowGuid, uint32 itemEntry, uint32 count, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return 0;
    }

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet."), charLowGuid);
        return 0;
    }

    // A bot keeps its profession tools, whoever asks: a guild gather order or an explicit
    // `.botcmd guilddeposit` must never empty its bags of the pick or knife it gathers with.
    if (BotAI::IsProfessionTool(sObjectMgr->GetItemTemplate(itemEntry)))
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' keeps its profession tools; item {} was not deposited."),
                bot->GetName(), itemEntry);
        return 0;
    }

    Guild* guild = bot->GetGuild();
    if (!guild)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is not in a guild."), bot->GetName());
        return 0;
    }

    EnsureBotBankRights(bot, guild);

    if (guild->GetPurchasedTabsSize() == 0)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guild '{}' has no bank tabs."), guild->GetName());
        return 0;
    }

    uint32 totalDeposited = 0;
    uint32 targetToDeposit = (count == 0) ? 0xFFFFFFFF : count;

    while (totalDeposited < targetToDeposit)
    {
        Item* matchingItem = nullptr;
        uint8 foundBag = NULL_BAG;
        uint8 foundSlot = NULL_SLOT;

        // Search backpack
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        {
            if (Item* it = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            {
                if (it->GetEntry() == itemEntry)
                {
                    matchingItem = it;
                    foundBag = INVENTORY_SLOT_BAG_0;
                    foundSlot = slot;
                    break;
                }
            }
        }

        // Search bags
        if (!matchingItem)
        {
            for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
            {
                if (Bag* bag = bot->GetBagByPos(bagSlot))
                {
                    for (uint8 slot = 0; slot < bag->GetBagSize(); ++slot)
                    {
                        if (Item* it = bag->GetItemByPos(slot))
                        {
                            if (it->GetEntry() == itemEntry)
                            {
                                matchingItem = it;
                                foundBag = bagSlot;
                                foundSlot = slot;
                                break;
                            }
                        }
                    }
                    if (matchingItem)
                        break;
                }
            }
        }

        if (!matchingItem)
            break;

        uint32 inStack = matchingItem->GetCount();
        ObjectGuid matchingItemGuid = matchingItem->GetGUID();
        uint32 remainingNeeded = targetToDeposit - totalDeposited;
        uint32 moveAmount = (remainingNeeded < inStack) ? remainingNeeded : 0; // 0 = entire stack
        uint32 actualMoved = (moveAmount > 0) ? moveAmount : inStack;

        // Try tab 0 first (merges into an existing stack there if one exists), then each
        // further purchased tab in order -- a multi-tab guild bank must not leave everything
        // after tab 0 untouched just because tab 0 personally happens to be full. Stops at the
        // first tab that actually accepts it.
        bool moved = false;
        for (uint8 tabId = 0; tabId < guild->GetPurchasedTabsSize(); ++tabId)
        {
            guild->SwapItemsWithInventory(bot, false, tabId, NULL_SLOT, foundBag, foundSlot, moveAmount);

            // SwapItemsWithInventory returns void and silently does nothing if this tab has no
            // room left (full, or every free slot already holds something else) -- without this
            // check the exact same stack gets "found" again next iteration and totalDeposited
            // keeps climbing while nothing actually moves, looping until it wraps a uint32
            // (targetToDeposit is 0xFFFFFFFF for a "deposit everything" call). Confirmed live
            // 2026-09-29: banking every resource type across 21 bots eventually filled the
            // guild's one tab and the next deposit call hung the entire world thread for good.
            Item* stillThere = (foundBag == INVENTORY_SLOT_BAG_0)
                ? bot->GetItemByPos(INVENTORY_SLOT_BAG_0, foundSlot)
                : (bot->GetBagByPos(foundBag) ? bot->GetBagByPos(foundBag)->GetItemByPos(foundSlot) : nullptr);
            if (!(stillThere && stillThere->GetGUID() == matchingItemGuid && stillThere->GetCount() == inStack))
            {
                moved = true;
                break;
            }
            // This tab had no room for it -- fall through and try the next one.
        }

        // No tab in the whole bank had room for this stack: stop instead of retrying it forever.
        if (!moved)
            break;

        totalDeposited += actualMoved;
    }

    if (handler)
    {
        if (totalDeposited > 0)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' deposited {}x item {} into guild bank."),
                bot->GetName(), totalDeposited, itemEntry);
        else
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' has no item {} in inventory to deposit."),
                bot->GetName(), itemEntry);
    }
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' deposited {}x item {} into guild bank (guild '{}').",
        bot->GetName(), totalDeposited, itemEntry, guild->GetName());

    return totalDeposited;
}

std::unordered_map<uint32, uint32> BotMgr::GuildBankTradeGoods(uint32 guildId) const
{
    std::unordered_map<uint32, uint32> counts;
    Guild* guild = sGuildMgr->GetGuildById(guildId);
    if (!guild)
        return counts;
    for (uint8 tabId = 0; tabId < guild->GetPurchasedTabsSize(); ++tabId)
    {
        for (uint8 slotId = 0; slotId < GUILD_BANK_MAX_SLOTS; ++slotId)
            if (Item const* item = guild->GetBankItem(tabId, slotId))
                if (ItemTemplate const* proto = item->GetTemplate(); proto && proto->Class == ITEM_CLASS_TRADE_GOODS)
                    counts[item->GetEntry()] += item->GetCount();
    }
    return counts;
}

uint32 BotMgr::GuildWithdrawItem(ObjectGuid::LowType charLowGuid, uint32 itemEntry, uint32 count, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return 0;
    }

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet."), charLowGuid);
        return 0;
    }

    Guild* guild = bot->GetGuild();
    if (!guild)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is not in a guild."), bot->GetName());
        return 0;
    }

    EnsureBotBankRights(bot, guild);

    uint32 totalWithdrawn = 0;
    uint32 targetToWithdraw = (count == 0) ? 1 : count;

    for (uint8 tabId = 0; tabId < guild->GetPurchasedTabsSize() && totalWithdrawn < targetToWithdraw; ++tabId)
    {
        for (uint8 slotId = 0; slotId < GUILD_BANK_MAX_SLOTS && totalWithdrawn < targetToWithdraw; ++slotId)
        {
            Item const* bankItem = guild->GetBankItem(tabId, slotId);
            if (!bankItem || bankItem->GetEntry() != itemEntry)
                continue;

            uint32 inBank = bankItem->GetCount();
            uint32 remainingNeeded = targetToWithdraw - totalWithdrawn;
            uint32 moveAmount = (remainingNeeded < inBank) ? remainingNeeded : 0; // 0 = entire stack
            uint32 actualMoved = (moveAmount > 0) ? moveAmount : inBank;

            guild->SwapItemsWithInventory(bot, true, tabId, slotId, NULL_BAG, NULL_SLOT, moveAmount);
            totalWithdrawn += actualMoved;
        }
    }

    if (handler)
    {
        if (totalWithdrawn > 0)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' withdrew {}x item {} from guild bank."),
                bot->GetName(), totalWithdrawn, itemEntry);
        else
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: item {} not found in guild bank (or no withdraw rights)."), itemEntry);
    }
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' withdrew {}x item {} from guild bank (guild '{}').",
        bot->GetName(), totalWithdrawn, itemEntry, guild->GetName());

    return totalWithdrawn;
}

void BotMgr::GuildDepositMoney(ObjectGuid::LowType charLowGuid, uint32 copper, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
        return;
    Player* bot = session->GetPlayer();
    if (!bot)
        return;
    Guild* guild = bot->GetGuild();
    if (!guild)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is not in a guild."), bot->GetName());
        return;
    }

    if (bot->GetMoney() < copper)
        copper = bot->GetMoney();

    if (copper == 0)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' has no money to deposit."), bot->GetName());
        return;
    }

    guild->HandleMemberDepositMoney(session, copper);
    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' deposited {} copper into guild bank."), bot->GetName(), copper);
}

void BotMgr::GuildWithdrawMoney(ObjectGuid::LowType charLowGuid, uint32 copper, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
        return;
    Player* bot = session->GetPlayer();
    if (!bot)
        return;
    Guild* guild = bot->GetGuild();
    if (!guild)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is not in a guild."), bot->GetName());
        return;
    }

    EnsureBotBankRights(bot, guild);

    bool ok = guild->HandleMemberWithdrawMoney(session, copper);
    if (handler)
    {
        if (ok)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' withdrew {} copper from guild bank."), bot->GetName(), copper);
        else
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: failed to withdraw {} copper (not enough funds or limit reached)."), copper);
    }
}

void BotMgr::DepositLooseResourcesToGuildBank(Player* bot)
{
    if (!bot || !bot->GetGuild())
        return;

    std::unordered_set<uint32> resourceEntries;
    auto collect = [&](Item* item)
    {
        ItemTemplate const* proto = item ? item->GetTemplate() : nullptr;
        if (proto && proto->Class == ITEM_CLASS_TRADE_GOODS)
            resourceEntries.insert(proto->ItemId);
    };

    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        collect(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
    for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
        if (Bag* bag = bot->GetBagByPos(bagSlot))
            for (uint8 slot = 0; slot < bag->GetBagSize(); ++slot)
                collect(bag->GetItemByPos(slot));

    // GuildDepositItem already refuses profession tools on its own; every entry collected above is
    // Trade Goods, never a tool, so no extra filtering needed here.
    for (uint32 itemEntry : resourceEntries)
        GuildDepositItem(bot->GetGUID().GetCounter(), itemEntry, 0, nullptr);
}

void BotMgr::GuildGather(ObjectGuid::LowType charLowGuid, uint32 itemEntry, uint32 targetCount, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return;
    }
    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet."), charLowGuid);
        return;
    }
    Guild* guild = bot->GetGuild();
    if (!guild)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is not in a guild."), bot->GetName());
        return;
    }

    EnsureBotBankRights(bot, guild);

    // Hand out a task with clean bags: bank whatever raw materials it's already carrying (worth
    // more in the guild bank than sold for coppers or just sitting there) and clear out grey
    // vendor trash / gear this bot has already outgrown. Without this, a bot that had been
    // leveling unattended for a long time could have zero room left for the very thing it's about
    // to be sent to fetch -- confirmed live 2026-09-29 across several of 21 bots.
    DepositLooseResourcesToGuildBank(bot);
    BotAI::PrepareBagsForTask(bot);

    // 1. Immediately deposit any matching items already held in inventory
    uint32 deposited = GuildDepositItem(charLowGuid, itemEntry, targetCount, nullptr);

    if (deposited >= targetCount)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: guildgather complete -- bot '{}' deposited all {}x item {} immediately from inventory."),
                bot->GetName(), deposited, itemEntry);
        _guildGatherOrders.erase(bot->GetGUID());
        DeleteGuildGatherOrder(bot->GetGUID());
        return;
    }

    uint32 remaining = targetCount - deposited;
    GuildGatherOrder order;
    order.itemEntry = itemEntry;
    order.targetCount = targetCount;
    order.gatheredCount = deposited;
    order.remainingCount = remaining;

    uint32 locMap = 0;
    float locX = 0.0f, locY = 0.0f, locZ = 0.0f;
    if (ResolveGatherLocationForItem(itemEntry, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), locMap, locX, locY, locZ))
    {
        order.targetMapId = locMap;
        order.targetX = locX;
        order.targetY = locY;
        order.targetZ = locZ;
        order.hasTargetLocation = true;

        if (bot->GetMapId() != locMap)
        {
            bot->TeleportTo(locMap, locX, locY, locZ, 0.0f);
            QueueTeleportAck(session);
        }
    }
    _guildGatherOrders[bot->GetGUID()] = order;
    SaveGuildGatherOrder(bot->GetGUID(), order);

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: guildgather order placed for bot '{}': need {}x item {} (already deposited {}x)."),
            bot->GetName(), remaining, itemEntry, deposited);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: guildgather order for bot '{}': item {} need {} (already deposited {}).",
        bot->GetName(), itemEntry, remaining, deposited);
}

void BotMgr::GatherOrder(ObjectGuid::LowType requesterCharLowGuid, uint32 itemEntry, uint32 count, ChatHandler* handler)
{
    Player* requester = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(requesterCharLowGuid));
    if (!requester)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), requesterCharLowGuid);
        return;
    }

    uint32 guildId = requester->GetGuildId();
    if (!guildId)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: '{}' is not in a guild -- gather orders only look at guild-mate bots."), requester->GetName());
        return;
    }

    // Pick an online guild bot that is NOT currently grouped (grouped bots follow their player/leader).
    Player* chosen = nullptr;
    for (Player* bot : GetOnlineBots())
    {
        if (bot->GetGuildId() != guildId)
            continue;
        if (bot->GetGroup())
            continue;
        bool busy = _guildGatherOrders.count(bot->GetGUID()) || _craftOrders.count(bot->GetGUID());
        if (!busy)
        {
            chosen = bot;
            break;
        }
        if (!chosen)
            chosen = bot;
    }

    if (!chosen)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online guild-mate bot found to gather item {}."), itemEntry);
        return;
    }

    GuildGather(chosen->GetGUID().GetCounter(), itemEntry, count, handler);
}

BotMgr::GuildGatherOrder const* BotMgr::GetGuildGatherOrder(ObjectGuid const& guid) const
{
    auto it = _guildGatherOrders.find(guid);
    return it != _guildGatherOrders.end() ? &it->second : nullptr;
}

BotMgr::CraftOrderState const* BotMgr::GetCraftOrder(ObjectGuid const& guid) const
{
    auto it = _craftOrders.find(guid);
    return it != _craftOrders.end() ? &it->second : nullptr;
}

void BotMgr::RetryGuildGatherLocation(ObjectGuid const& guid)
{
    auto it = _guildGatherOrders.find(guid);
    if (it == _guildGatherOrders.end())
        return;

    WorldSession* session = FindBotSession(guid.GetCounter());
    Player* bot = session ? session->GetPlayer() : nullptr;
    if (!bot)
        return;

    uint32 locMap = 0;
    float locX = 0.0f, locY = 0.0f, locZ = 0.0f;
    if (!ResolveGatherLocationForItem(it->second.itemEntry, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), locMap, locX, locY, locZ))
        return;

    it->second.targetMapId = locMap;
    it->second.targetX = locX;
    it->second.targetY = locY;
    it->second.targetZ = locZ;
    it->second.hasTargetLocation = true;
    SaveGuildGatherOrder(guid, it->second);

    // Only actually teleport on a real map change (no automated cross-continent travel exists
    // here, so that one genuinely has no walkable alternative). Same map: just point the order at
    // the new spot and let UpdateSoloWorld's own "dist > 40 -> mount up and walk" logic (already
    // used for the very first assignment) carry the bot there like it would anywhere else --
    // confirmed live 2026-09-29 as a real problem at fleet scale: every retry teleporting
    // unconditionally had bots instantly hopping node to node / fishing hole to fishing hole with
    // no travel time at all, however far apart they actually were.
    if (bot->GetMapId() != locMap)
    {
        bot->TeleportTo(locMap, locX, locY, locZ, 0.0f);
        QueueTeleportAck(session);
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(guid), "BotMgr: guild gather order for bot '{}' found no matching node nearby -- re-teleporting to a fresh location on a different continent for item {}.",
            bot->GetName(), it->second.itemEntry);
    }
    else
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(guid), "BotMgr: guild gather order for bot '{}' found no matching node nearby -- walking to a fresh location for item {}.",
            bot->GetName(), it->second.itemEntry);
    }
}

void BotMgr::LoadGuildGatherOrders()
{
    // Ensure database table exists
    CharacterDatabase.DirectExecute(
        "CREATE TABLE IF NOT EXISTS mod_coa_bot_guild_gather_orders ("
        "  bot_guid INT UNSIGNED NOT NULL PRIMARY KEY,"
        "  item_entry INT UNSIGNED NOT NULL,"
        "  target_count INT UNSIGNED NOT NULL,"
        "  gathered_count INT UNSIGNED NOT NULL,"
        "  remaining_count INT UNSIGNED NOT NULL,"
        "  target_map INT UNSIGNED NOT NULL,"
        "  target_x FLOAT NOT NULL,"
        "  target_y FLOAT NOT NULL,"
        "  target_z FLOAT NOT NULL,"
        "  has_target_location TINYINT UNSIGNED NOT NULL DEFAULT 0"
        ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;"
    );

    QueryResult result = CharacterDatabase.Query(
        "SELECT bot_guid, item_entry, target_count, gathered_count, remaining_count, target_map, target_x, target_y, target_z, has_target_location "
        "FROM mod_coa_bot_guild_gather_orders"
    );

    if (!result)
        return;

    uint32 count = 0;
    do
    {
        Field* fields = result->Fetch();
        uint32 lowGuid = fields[0].Get<uint32>();
        ObjectGuid botGuid = ObjectGuid::Create<HighGuid::Player>(lowGuid);

        GuildGatherOrder order;
        order.itemEntry = fields[1].Get<uint32>();
        order.targetCount = fields[2].Get<uint32>();
        order.gatheredCount = fields[3].Get<uint32>();
        order.remainingCount = fields[4].Get<uint32>();
        order.targetMapId = fields[5].Get<uint32>();
        order.targetX = fields[6].Get<float>();
        order.targetY = fields[7].Get<float>();
        order.targetZ = fields[8].Get<float>();
        order.hasTargetLocation = fields[9].Get<uint8>() != 0;

        _guildGatherOrders[botGuid] = order;
        ++count;
    } while (result->NextRow());

    LOG_INFO("module.coa-playerbots", "BotMgr: Loaded {} guild gather orders from database.", count);
}

void BotMgr::SaveGuildGatherOrder(ObjectGuid const& guid, GuildGatherOrder const& order)
{
    CharacterDatabase.Execute(
        "REPLACE INTO mod_coa_bot_guild_gather_orders "
        "(bot_guid, item_entry, target_count, gathered_count, remaining_count, target_map, target_x, target_y, target_z, has_target_location) "
        "VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {})",
        guid.GetCounter(), order.itemEntry, order.targetCount, order.gatheredCount, order.remainingCount,
        order.targetMapId, order.targetX, order.targetY, order.targetZ, order.hasTargetLocation ? 1 : 0
    );
}

void BotMgr::DeleteGuildGatherOrder(ObjectGuid const& guid)
{
    CharacterDatabase.Execute("DELETE FROM mod_coa_bot_guild_gather_orders WHERE bot_guid = {}", guid.GetCounter());
}

void BotMgr::CraftOrder(ObjectGuid::LowType requesterCharLowGuid, uint32 itemEntry, uint32 count, ChatHandler* handler)
{
    Player* requester = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(requesterCharLowGuid));
    if (!requester)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), requesterCharLowGuid);
        return;
    }

    uint32 guildId = requester->GetGuildId();
    if (!guildId)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: '{}' is not in a guild -- crafting orders only look at guild-mate bots."), requester->GetName());
        return;
    }

    auto const& index = CraftingRecipeIndex();
    auto recipeItr = index.find(itemEntry);
    if (recipeItr == index.end())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no known recipe produces item {}."), itemEntry);
        return;
    }

    // Prefer a guild-mate bot that already has enough reagents to start right away; fall back
    // to the first one found that at least knows the recipe (it'll wait on reagents instead).
    Player* crafter = nullptr;
    uint32 chosenSpell = 0;
    for (Player* bot : GetOnlineBots())
    {
        if (bot->GetGuildId() != guildId)
            continue;
        for (uint32 spellId : recipeItr->second)
        {
            if (!bot->HasSpell(spellId))
                continue;
            SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
            if (!info)
                continue;
            bool ready = CrafterHasReagentsFor(bot, info);
            if (!crafter || ready)
            {
                crafter = bot;
                chosenSpell = spellId;
            }
            if (ready)
                break;
        }
        if (crafter && CrafterHasReagentsFor(crafter, sSpellMgr->GetSpellInfo(chosenSpell)))
            break;
    }

    if (!crafter)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online guild-mate bot knows a recipe for item {}."), itemEntry);
        return;
    }

    _craftOrders[crafter->GetGUID()] = { requester->GetGUID(), chosenSpell, itemEntry, count };

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: craft order placed -- bot '{}' will craft {}x item {} for '{}' (spell {})."),
            crafter->GetName(), count, itemEntry, requester->GetName(), chosenSpell);
    LOG_INFO("module.coa-playerbots", "BotMgr: craft order placed -- bot '{}' crafting {}x item {} for '{}' (spell {}).",
        crafter->GetName(), count, itemEntry, requester->GetName(), chosenSpell);
}

std::vector<std::string> BotMgr::GetGuildRosterInfo(Player* commander) const
{
    std::vector<std::string> lines;
    uint32 guildId = commander ? commander->GetGuildId() : 0;
    if (!guildId)
        return lines;

    for (Player* bot : GetOnlineBots())
    {
        if (bot->GetGuildId() != guildId)
            continue;

        std::string professions;
        for (ProfessionSkillEntry const& entry : PROFESSION_SKILLS)
        {
            if (!bot->HasSkill(entry.skillId))
                continue;
            if (!professions.empty())
                professions += ",";
            professions += std::string(entry.name) + "=" + std::to_string(bot->GetSkillValue(entry.skillId));
        }

        // "item N" was the raw entry id -- confirmed live this reads as meaningless noise to a
        // player ("gathering 20x item 2450") since nothing on the client side ever resolves it.
        // Real item names contain no ":" (the wire delimiter), so this is safe to inline as-is.
        auto itemName = [](uint32 itemEntry) -> std::string
        {
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemEntry);
            return proto ? proto->Name1 : ("item " + std::to_string(itemEntry));
        };

        std::string task = "idle";
        uint32 taskItemEntry = 0; // 0 == idle, no tooltip -- see docs/addon-protocol.md's ROSTER row
        if (auto craftItr = _craftOrders.find(bot->GetGUID()); craftItr != _craftOrders.end())
        {
            taskItemEntry = craftItr->second.itemEntry;
            task = "crafting " + std::to_string(craftItr->second.remainingCount) + "x " + itemName(taskItemEntry);
        }
        else if (auto gatherItr = _guildGatherOrders.find(bot->GetGUID()); gatherItr != _guildGatherOrders.end())
        {
            taskItemEntry = gatherItr->second.itemEntry;
            uint32 target = gatherItr->second.targetCount ? gatherItr->second.targetCount : 1;
            uint32 gathered = gatherItr->second.gatheredCount;
            uint32 percent = std::min<uint32>(100, (gathered * 100) / target);
            task = "gathering " + itemName(taskItemEntry) + " (" + std::to_string(gathered) + "/" + std::to_string(target) + " - " + std::to_string(percent) + "%)";
        }
        else if (std::string goldTask = BotEconomy::GoldOrderTask(bot); !goldTask.empty())
            task = goldTask;

        // Trailing itemEntry field (added for the task board's item tooltip, see
        // docs/addon-protocol.md) -- task's item *name* was already resolved server-side above,
        // but a real GameTooltip needs the id, not just the name, to show icon/stats.
        lines.push_back("ROSTER:" + std::to_string(bot->GetGUID().GetCounter()) + ":" + bot->GetName() + ":" +
            std::to_string(uint32(bot->getClass())) + ":" + std::to_string(bot->GetLevel()) + ":" + task + ":" +
            professions + ":" + std::to_string(taskItemEntry));
    }
    return lines;
}

namespace
{
// Shared chunking helper for both catalog replies below -- packs by actual byte length rather
// than a fixed item count, so a reply body never risks exceeding WoW's real ~255-byte chat
// length cap no matter how long a particular item's name turns out to be (GetRecipeCatalog in
// particular draws from the full item_template, not just Trade Goods -- confirmed some item
// names on this realm run past 100 characters, so a fixed "N items per chunk" count sized only
// against gatherable materials' shorter names would not have been safe there).
constexpr std::size_t CATALOG_CHUNK_BUDGET_BYTES = 200;

void AppendCatalogChunks(std::vector<std::string>& lines, std::string const& prefix, std::vector<GatherCategoryItem> const& items)
{
    std::string body;
    for (GatherCategoryItem const& item : items)
    {
        std::string entryStr = std::to_string(item.entry) + "," + item.name;
        if (!body.empty() && body.size() + 1 + entryStr.size() > CATALOG_CHUNK_BUDGET_BYTES)
        {
            lines.push_back(prefix + body);
            body.clear();
        }
        if (!body.empty())
            body += "|";
        body += entryStr;
    }
    if (!body.empty())
        lines.push_back(prefix + body);
}

std::string RecipeProfessionName(uint32 spellId)
{
    auto bounds = sSpellMgr->GetSkillLineAbilityMapBounds(spellId);
    for (auto itr = bounds.first; itr != bounds.second; ++itr)
    {
        uint32 skillLine = itr->second->SkillLine;
        for (ProfessionSkillEntry const& profession : PROFESSION_SKILLS)
            if (profession.skillId == skillLine)
                return profession.name;
    }
    return {};
}
}

std::vector<std::string> BotMgr::GetGatherCatalog() const
{
    std::vector<std::string> lines;
    for (auto const& [category, items] : GatherableCatalog())
        AppendCatalogChunks(lines, "GCAT:" + category + ":", items);
    return lines;
}

std::vector<std::string> BotMgr::GetRecipeCatalog(Player* commander) const
{
    std::vector<std::string> lines;
    uint32 guildId = commander ? commander->GetGuildId() : 0;
    if (!guildId)
        return lines;

    // Same "knows a recipe" definition CraftOrder itself uses (Player::HasSpell on a real
    // SPELL_EFFECT_CREATE_ITEM spell) -- only offer the addon items a guild-mate bot can
    // *actually* craft right now, per the user's explicit ask, not every recipe that exists.
    std::unordered_map<std::string, std::vector<GatherCategoryItem>> knownByProfession;
    std::unordered_set<uint32> seen;
    for (auto const& [itemEntry, spellIds] : CraftingRecipeIndex())
    {
        if (seen.count(itemEntry))
            continue;
        bool knownByGuildBot = false;
        std::string professionName;
        for (Player* bot : GetOnlineBots())
        {
            if (bot->GetGuildId() != guildId)
                continue;
            for (uint32 spellId : spellIds)
            {
                if (bot->HasSpell(spellId))
                {
                    knownByGuildBot = true;
                    std::string resolvedProfession = RecipeProfessionName(spellId);
                    if (!resolvedProfession.empty())
                        professionName = resolvedProfession;
                    if (!professionName.empty())
                        break;
                }
            }
            if (!professionName.empty())
                break;
        }
        if (knownByGuildBot)
        {
            if (professionName.empty())
                professionName = "Other";
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemEntry);
            knownByProfession[professionName].push_back(
                { itemEntry, proto ? proto->Name1 : ("item " + std::to_string(itemEntry)) });
            seen.insert(itemEntry);
        }
    }

    auto appendProfession = [&](std::string const& professionName)
    {
        auto itr = knownByProfession.find(professionName);
        if (itr == knownByProfession.end())
            return;
        std::vector<GatherCategoryItem>& items = itr->second;
        std::sort(items.begin(), items.end(),
            [](GatherCategoryItem const& a, GatherCategoryItem const& b) { return a.name < b.name; });
        AppendCatalogChunks(lines, "RCAT:" + professionName + ":", items);
    };
    for (ProfessionSkillEntry const& profession : PROFESSION_SKILLS)
        appendProfession(profession.name);
    appendProfession("Other");
    return lines;
}

void BotMgr::DumpRecipeCoverage(ChatHandler* handler) const
{
    if (!handler)
        return;

    std::vector<Player*> bots = GetOnlineBots();

    std::unordered_map<uint32, std::unordered_set<uint32>> itemsBySkillLine;
    std::unordered_set<uint32> itemsUnresolvedSkillLine;

    for (auto const& [itemEntry, spellIds] : CraftingRecipeIndex())
    {
        uint32 resolvedSkillLine = 0;
        bool anyBotKnows = false;
        for (uint32 spellId : spellIds)
        {
            for (Player* bot : bots)
            {
                if (bot->HasSpell(spellId))
                {
                    anyBotKnows = true;
                    break;
                }
            }
            if (anyBotKnows)
            {
                auto bounds = sSpellMgr->GetSkillLineAbilityMapBounds(spellId);
                if (bounds.first != bounds.second)
                    resolvedSkillLine = bounds.first->second->SkillLine;
                break;
            }
        }
        if (!anyBotKnows)
            continue;
        if (resolvedSkillLine)
            itemsBySkillLine[resolvedSkillLine].insert(itemEntry);
        else
            itemsUnresolvedSkillLine.insert(itemEntry);
    }

    handler->PSendSysMessage(BotStrings::Tr("BotMgr: recipe coverage across {} online bot(s) (live sSpellMgr/HasSpell data, not the stale spell_dbc SQL export):"), uint32(bots.size()));
    for (ProfessionSkillEntry const& entry : PROFESSION_SKILLS)
    {
        auto itr = itemsBySkillLine.find(entry.skillId);
        uint32 count = itr != itemsBySkillLine.end() ? uint32(itr->second.size()) : 0;
        handler->PSendSysMessage(BotStrings::Tr("  {}: {} distinct craftable item(s)"), entry.name, count);
    }
    handler->PSendSysMessage(BotStrings::Tr("  (custom/unresolved skill line): {} distinct craftable item(s)"), uint32(itemsUnresolvedSkillLine.size()));
}

// Called from Update() every tick, same cadence as the guildgather order drain. Casts are
// naturally throttled to "at most one per bot per tick" just by this loop's own shape -- no
// separate cooldown tracking needed since tradeskill casts aren't on the GCD.
void BotMgr::ProcessCraftOrders()
{
    if (_craftOrders.empty())
        return;

    for (auto itr = _craftOrders.begin(); itr != _craftOrders.end(); )
    {
        Player* crafter = FindBotPlayer(itr->first.GetCounter());
        if (!crafter || CoaTraining::Owns(crafter->GetGUID()) || !crafter->IsInWorld())
        {
            ++itr;
            continue;
        }

        SpellInfo const* info = sSpellMgr->GetSpellInfo(itr->second.spellId);
        if (!info)
        {
            itr = _craftOrders.erase(itr);
            continue;
        }

        uint32 itemEntry = itr->second.itemEntry;

        // A cast was already fired on an earlier tick -- don't start another one on top of it
        // (some tradeskill recipes have a real cast time, not just instant ones; recasting
        // mid-cast would interrupt and restart it forever, never letting it finish). Wait for
        // it to actually finish, then check whether it produced anything.
        if (itr->second.awaitingCastResult)
        {
            if (crafter->IsNonMeleeSpellCast(false))
            {
                ++itr; // still casting -- check again next tick
                continue;
            }

            itr->second.awaitingCastResult = false;
            uint32 producedThisCast = crafter->GetItemCount(itemEntry, false) - itr->second.itemCountBeforeCast;
            if (!producedThisCast)
            {
                LOG_INFO("module.coa-playerbots", "BotMgr: craft order cast for bot '{}' (spell {}) finished but produced nothing -- will retry.",
                    crafter->GetName(), itr->second.spellId);
                ++itr;
                continue;
            }

            itr->second.remainingCount = (producedThisCast >= itr->second.remainingCount) ? 0 : itr->second.remainingCount - producedThisCast;
            if (itr->second.remainingCount > 0)
            {
                ++itr;
                continue;
            }
            // falls through to the mail-and-complete block below
        }
        else
        {
            if (!CrafterHasReagentsFor(crafter, info))
            {
                ++itr; // still waiting on reagents -- retry next tick
                continue;
            }

            itr->second.itemCountBeforeCast = crafter->GetItemCount(itemEntry, false);
            SpellCastResult result = crafter->CastSpell(crafter, itr->second.spellId, false);
            if (result != SPELL_CAST_OK)
            {
                LOG_INFO("module.coa-playerbots", "BotMgr: craft order cast failed for bot '{}' (spell {}, result {}) -- will retry.",
                    crafter->GetName(), itr->second.spellId, uint32(result));
                ++itr;
                continue;
            }

            itr->second.awaitingCastResult = true;
            ++itr; // check back once the cast (instant or not) has actually resolved
            continue;
        }

        // remainingCount == 0 here -- order complete: mail every matching stack currently in
        // the crafter's bags (the items this order itself just produced -- nothing else grants
        // this same itemEntry to a bot mid-order) to the requester.
        ObjectGuid::LowType requesterLowGuid = itr->second.requesterGuid.GetCounter();
        uint32 mailed = 0;

        auto mailIfMatch = [&](Item* item)
        {
            if (item && item->GetEntry() == itemEntry)
            {
                mailed += item->GetCount();
                MailCraftedItem(crafter, requesterLowGuid, item, "Crafting order complete");
            }
        };
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            mailIfMatch(crafter->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
        for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
            if (Bag* pBag = crafter->GetBagByPos(bag))
                for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                    mailIfMatch(pBag->GetItemByPos(j));

        LOG_INFO("module.coa-playerbots", "BotMgr: craft order complete -- bot '{}' mailed {}x item {} to guid {}.",
            crafter->GetName(), mailed, itemEntry, requesterLowGuid);
        itr = _craftOrders.erase(itr);
    }
}

void BotMgr::Invite(ObjectGuid::LowType charLowGuid, std::string const& targetNameIn, ChatHandler* handler)
{
    std::string targetName = targetNameIn;
    WorldSession* session = FindBotSession(charLowGuid);
    if (!session)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {} (spawn it first)."), charLowGuid);
        return;
    }

    Player* bot = session->GetPlayer();
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot session for guid {} has no Player yet (login still pending?)."), charLowGuid);
        return;
    }

    // Debug/testing convenience: a purely numeric target is a character guid, resolved to the
    // bot's own name here so console input never has to carry a non-ASCII name.
    if (!targetName.empty() && targetName.size() <= 12 && std::all_of(targetName.begin(), targetName.end(), [](char c) { return c >= '0' && c <= '9'; }))
    {
        if (Player* target = FindBotPlayer(uint32(std::stoul(targetName))))
            targetName = target->GetName();
    }

    // CMSG_GROUP_INVITE's real body: a null-terminated target name, then a padding uint32
    // (unused by the handler) -- see WorldSession::HandleGroupInviteOpcode.
    WorldPacket packet;
    packet << targetName;
    packet << uint32(0);
    session->HandleGroupInviteOpcode(packet);

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: '{}' invited '{}' -- check .botcmd acceptinvite on the target if it's another bot."), bot->GetName(), targetName);
}

void BotMgr::Kill(ObjectGuid::LowType charLowGuid, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    Player* bot = session ? session->GetPlayer() : nullptr;
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {} (spawn it first)."), charLowGuid);
        return;
    }

    if (!bot->IsAlive())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is already dead."), bot->GetName());
        return;
    }

    Unit::Kill(bot, bot);

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' killed."), bot->GetName());
}

void BotMgr::DespawnBot(ObjectGuid::LowType charLowGuid, ChatHandler* handler)
{
    auto itr = std::find_if(_botSessions.begin(), _botSessions.end(), [charLowGuid](WorldSession* session)
    {
        Player* bot = session->GetPlayer();
        return bot && bot->GetGUID().GetCounter() == charLowGuid;
    });

    if (itr == _botSessions.end())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return;
    }

    WorldSession* session = *itr;
    std::string name = session->GetPlayer() ? session->GetPlayer()->GetName() : "?";

    // Same shape as the failure-path cleanup already used in SpawnBot: LogoutPlayer
    // saves+removes the Player from world, but does not delete the WorldSession
    // itself -- that's still on us, same as any other owner of a WorldSession.
    ObjectGuid botGuid = session->GetPlayer() ? session->GetPlayer()->GetGUID() : ObjectGuid::Empty;

    // Must run before LogoutPlayer(true): that call saves the character, and _SaveAuras() rewrites
    // character_aura from the Player's live aura list.
    StripStormbringerResidualAuras(session->GetPlayer());

    session->LogoutPlayer(true);
    delete session;
    _botSessions.erase(itr);
    _botSessionByLowGuid.erase(charLowGuid);
    _botOnlineSince.erase(charLowGuid);
    // A despawned companion must not keep a pool tag or a party-leave clock behind.
    StripPoolEntry(charLowGuid);
    _resurrectSpellCache.Erase(botGuid.GetRawValue());
    _aiWaitMs.erase(botGuid);
    CoaBotScheduling::Forget(botGuid);
    // Also drop it from the pending-teleport-ack queue if it's there -- otherwise
    // the next Update() tick would call FinishPendingTeleport on a freed session.
    _pendingTeleportAck.erase(std::remove(_pendingTeleportAck.begin(), _pendingTeleportAck.end(), session), _pendingTeleportAck.end());
    BotAI::Forget(botGuid);

    LOG_INFO("module.coa-playerbots", "BotMgr: despawned bot '{}' (guid {}).", name, charLowGuid);
    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' despawned."), name);
}

uint32 BotMgr::LogoutAllBots()
{
    _pendingAutoLoginQueue.clear();
    uint32 saved = 0;
    // The sessions themselves are left alone: a login still in flight holds a pointer to its session, and the
    // process is about to end anyway.
    for (WorldSession* session : _botSessions)
    {
        if (!session->GetPlayer())
            continue;
        StripStormbringerResidualAuras(session->GetPlayer());
        session->LogoutPlayer(true);
        ++saved;
    }
    _aiWaitMs.clear();
    CoaBotScheduling::Clear();
    _botOnlineSince.clear();
    LOG_INFO("module.coa-playerbots", "BotMgr: saved and logged out {} companion(s) for shutdown.", saved);
    return saved;
}

uint32 BotMgr::DespawnAllBots()
{
    _pendingAutoLoginQueue.clear();
    std::vector<ObjectGuid::LowType> onlineGuids;
    onlineGuids.reserve(_botSessions.size());
    for (WorldSession* session : _botSessions)
        if (Player* bot = session->GetPlayer())
            onlineGuids.push_back(bot->GetGUID().GetCounter());
    for (ObjectGuid::LowType guid : onlineGuids)
        DespawnBot(guid, nullptr);
    return uint32(onlineGuids.size());
}

void BotMgr::PurgeCustomRaceBots(ChatHandler* handler)
{
    std::vector<uint32> const accountIds = GetRegisteredBotAccountIds();
    if (accountIds.empty())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: deleted 0 custom race bot(s)."));
        return;
    }
    std::ostringstream accountIdList;
    for (uint32 accountId : accountIds)
        accountIdList << accountId << ",";
    std::string idList = accountIdList.str();
    idList.pop_back();

    QueryResult chars = CharacterDatabase.Query(
        "SELECT guid, account FROM characters WHERE account IN ({}) AND race > 11", idList);
    uint32 deleted = 0;
    if (chars)
    {
        do
        {
            Field* fields = chars->Fetch();
            ObjectGuid::LowType guid = fields[0].Get<uint32>();
            uint32 accountId = fields[1].Get<uint32>();
            if (FindBotSession(guid))
                DespawnBot(guid, nullptr);
            Player::DeleteFromDB(guid, accountId, true, true);
            ++deleted;
        } while (chars->NextRow());
    }
    LOG_INFO("module.coa-playerbots", "BotMgr: deleted {} custom race bot(s).", deleted);
    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: deleted {} custom race bot(s)."), deleted);
}

void BotMgr::PurgeAllBots(ChatHandler* handler)
{
    // Despawn every online bot first -- every session in _botSessions is one of ours (BotMgr
    // never tracks a real client's session here), and DeleteFromDB below would otherwise be
    // deleting a character row still logged in.
    std::vector<ObjectGuid::LowType> onlineGuids;
    onlineGuids.reserve(_botSessions.size());
    for (WorldSession* session : _botSessions)
        if (Player* bot = session->GetPlayer())
            onlineGuids.push_back(bot->GetGUID().GetCounter());
    for (ObjectGuid::LowType guid : onlineGuids)
        DespawnBot(guid, nullptr);

    // Same account lookup QueueAllBotsForAutoLogin already uses to find every bot-hosting
    // account, so this catches bots that were never logged in this session too, not just the
    // ones just despawned above.
    std::vector<uint32> const accountIds = GetRegisteredBotAccountIds();
    if (accountIds.empty())
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no bot-hosting accounts found, nothing to purge."));
        return;
    }

    std::ostringstream accountIdList;
    for (uint32 accountId : accountIds)
        accountIdList << accountId << ",";
    std::string idList = accountIdList.str();
    idList.pop_back();

    QueryResult chars = CharacterDatabase.Query(
        "SELECT guid, account FROM characters WHERE account IN ({})", idList);
    uint32 deleted = 0;
    if (chars)
    {
        do
        {
            Field* fields = chars->Fetch();
            ObjectGuid::LowType guid = fields[0].Get<uint32>();
            uint32 accountId = fields[1].Get<uint32>();
            // deleteFinally=true: a hard delete, not the recycle-bin soft delete a real player's
            // ".character erase" leaves behind -- there's no reason to keep a purged bot's row
            // around, and leaving it would just block CharacterCreate from reusing its name.
            Player::DeleteFromDB(guid, accountId, true, true);
            ++deleted;
        } while (chars->NextRow());
    }

    // Use the core account lifecycle, including bans, mute records and script hooks.
    // Retain shared accounts when another realm still owns characters.
    uint32 deletedAccounts = 0;
    for (uint32 accountId : accountIds)
    {
        QueryResult otherRealm = LoginDatabase.Query(
            "SELECT 1 FROM realmcharacters WHERE acctid = {} AND realmid <> {} AND numchars > 0 LIMIT 1",
            accountId, realm.Id.Realm);
        if (!otherRealm && AccountMgr::DeleteAccount(accountId) == AOR_OK)
            ++deletedAccounts;
    }

    LOG_INFO("module.coa-playerbots", "BotMgr: purged {} bot character(s) and {} bot-hosting account(s).",
        deleted, deletedAccounts);
    BotSpawn::ResetAccountLookupCache();
    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: purged {} bot character(s) and {} bot account(s). Use .botcmd spawnrandom or "
            ".botcmd spawnleveled to create a fresh population."), deleted, deletedAccounts);
}

void BotMgr::ListAuras(ObjectGuid::LowType charLowGuid, ChatHandler* handler)
{
    Player* target = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
    if (!target)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), charLowGuid);
        return;
    }

    if (handler)
    {
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: auras on '{}' (guid {}), health {}/{} (mana {}/{}):"),
            target->GetName(), charLowGuid,
            target->GetHealth(), target->GetMaxHealth(),
            target->GetPower(POWER_MANA), target->GetMaxPower(POWER_MANA));
        handler->PSendSysMessage(BotStrings::Tr("  Intellect={:.2f} Spirit={:.2f} manaRegenFlat={:.4f} manaRegenInterruptedFlat={:.4f} inCombat={}"),
            target->GetStat(STAT_INTELLECT), target->GetStat(STAT_SPIRIT),
            target->GetFloatValue(static_cast<uint16>(UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER) + AsUnderlyingType(POWER_MANA)),
            target->GetFloatValue(static_cast<uint16>(UNIT_FIELD_POWER_REGEN_INTERRUPTED_FLAT_MODIFIER) + AsUnderlyingType(POWER_MANA)),
            target->IsInCombat());
        handler->PSendSysMessage(BotStrings::Tr("  meleeCrit={:.4f}% offhandCrit={:.4f}% rangedCrit={:.4f}% expertise={} offhandExpertise={} ratingMultCritMelee={:.4f}"),
            target->GetFloatValue(PLAYER_CRIT_PERCENTAGE),
            target->GetFloatValue(PLAYER_OFFHAND_CRIT_PERCENTAGE),
            target->GetFloatValue(PLAYER_RANGED_CRIT_PERCENTAGE),
            target->GetUInt32Value(PLAYER_EXPERTISE),
            target->GetUInt32Value(PLAYER_OFFHAND_EXPERTISE),
            target->GetRatingMultiplier(CR_CRIT_MELEE));
        Item* rangedWeapon = target->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
        handler->PSendSysMessage(BotStrings::Tr("  rangedWeaponEquipped={} mainWeaponEquipped={}"),
            rangedWeapon ? "是" : "否",
            target->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND) ? "是" : "否");
    }

    uint32 count = 0;
    for (auto const& [spellId, application] : target->GetAppliedAuras())
    {
        Aura* aura = application->GetBase();
        SpellInfo const* spellInfo = aura->GetSpellInfo();
        bool preventsRegen = aura->HasEffectType(SPELL_AURA_PREVENT_REGENERATE_POWER);

        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("  [{}] '{}' stacks={} duration={}ms{}"),
                spellId,
                spellInfo->SpellName[handler->GetSessionDbcLocale()],
                aura->GetStackAmount(),
                aura->GetDuration(),
                preventsRegen ? " <- 阻止法力回复" : "");
        ++count;
    }

    if (count == 0 && handler)
        handler->PSendSysMessage(BotStrings::Tr("  (no auras)"));

    LOG_INFO("module.coa-playerbots", "BotMgr: ListAuras dumped {} auras for '{}' (guid {}).", count, target->GetName(), charLowGuid);
}

void BotMgr::RunChatCommand(ObjectGuid::LowType charLowGuid, std::string const& command, ChatHandler* handler)
{
    Player* target = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
    if (!target)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), charLowGuid);
        return;
    }

    ChatHandler asPlayer(target->GetSession());
    bool result = asPlayer.ParseCommands(command);

    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: ran '{}' as '{}', ParseCommands returned {}."), command, target->GetName(), result);
}

void BotMgr::HasSpells(ObjectGuid::LowType charLowGuid, std::vector<uint32> const& spellIds, ChatHandler* handler)
{
    Player* target = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
    if (!target)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no online player with guid {} found."), charLowGuid);
        return;
    }

    if (!handler)
        return;

    for (uint32 spellId : spellIds)
        handler->PSendSysMessage(BotStrings::Tr("  HasSpell({}) = {}"), spellId, target->HasSpell(spellId));
}

void BotMgr::AttackNearestHostile(ObjectGuid::LowType charLowGuid, float range, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    Player* bot = session ? session->GetPlayer() : nullptr;
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return;
    }

    if (range <= 0.0f)
        range = 30.0f;

    // Same "nearest hostile via a grid searcher" shape as Creature::SelectNearestTarget, using
    // a local Unit-compatible reimplementation of Acore::NearestHostileUnitCheck (that helper's
    // own check type only accepts a Creature const*, a Player can't use it directly). This
    // used to use AnyUnfriendlyUnitInObjectRangeCheck + UnitLastSearcher instead, which finds
    // whichever hostile the grid traversal happens to visit *last* -- not the nearest one --
    // so a bot could "attack nearest" and end up charging a target on the far side of its
    // search radius while a real nearest enemy stood right next to it.
    Unit* target = nullptr;
    NearestHostileUnitInObjectRangeCheck check(bot, range);
    Acore::UnitLastSearcher<NearestHostileUnitInObjectRangeCheck> searcher(bot, target, check);
    Cell::VisitObjects(bot, searcher, range);

    if (!target)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no hostile unit found within {} yards of '{}'."), range, bot->GetName());
        return;
    }

    LOG_INFO("module.coa-playerbots", "BotMgr: pre-Attack diagnostics: botAlive={} targetAlive={} sameMap={} samePhase={} (botPhase={} targetPhase={}) botMounted={} priorVictim={}.",
        bot->IsAlive(), target->IsAlive(), bot->IsInMap(target), bot->InSamePhase(target),
        bot->GetPhaseMask(), target->GetPhaseMask(), bot->IsMounted(),
        bot->GetVictim() ? bot->GetVictim()->GetName() : "<null>");
    bool attacked = bot->Attack(target, true);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: Attack() on '{}' returned {}; GetVictim() is now {}; attackers count {}.",
        target->GetName(), attacked, bot->GetVictim() ? bot->GetVictim()->GetName() : "<null>", bot->getAttackers().size());
    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("BotMgr: bot '{}' is now attacking '{}' (Attack() returned {})."), bot->GetName(), target->GetName(), attacked);
}

void BotMgr::SetRole(ObjectGuid::LowType charLowGuid, std::string const& roleName, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    Player* bot = session ? session->GetPlayer() : nullptr;
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return;
    }

    std::string normalized = roleName;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), ::tolower);

    if (normalized == "auto")
    {
        BotAI::ClearRoleOverride(bot->GetGUID());
        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        BotRole autoRole = BotAI::GetRoleForClassSpec(bot->getClass(), activeSpec);
        char const* specName = BotAI::GetSpecName(bot->getClass(), activeSpec);
        char const* roleStr = RoleToString(autoRole);
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr::SetRole: bot '{}' role reset to auto (detected {} from spec {} '{}').",
            bot->GetName(), roleStr, activeSpec, specName ? specName : "unknown");
        if (handler)
            handler->PSendSysMessage("BotMgr: 机器人“{}”的职业定位已重置为自动（根据专精 {}“{}”判定为{}）。",
                bot->GetName(), activeSpec, specName ? specName : "未知", RoleToChineseName(autoRole));
        return;
    }

    BotRole role;
    if (normalized == "dps")
        role = BotRole::Dps;
    else if (normalized == "tank")
        role = BotRole::Tank;
    else if (normalized == "healer")
        role = BotRole::Healer;
    else if (normalized == "support")
        role = BotRole::Support;
    else
    {
        if (handler)
            handler->PSendSysMessage("BotMgr: 未知的职业定位“{}”，可选值为 dps、tank、healer、support 或 auto。", roleName);
        return;
    }

    // A role pick must actually correspond to a spec this class has -- most classes have no
    // Tank spec at all, several have no Healer spec either (see ClassSpecRoles.cpp's table).
    // Picking one of those roles anyway would just leave the bot's spec/talents mismatched
    // with what BotAI::Update now thinks its role is, silently breaking its rotation. If the
    // bot's current spec already satisfies the requested role, FindSpecForRole returns it
    // unchanged and no spec switch happens at all.
    uint32 currentSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    uint32 targetSpec = BotAI::FindSpecForRole(bot->getClass(), role, currentSpec);
    if (!targetSpec)
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr::SetRole: bot '{}' (class {}) has no {} spec available -- role change refused.",
            bot->GetName(), uint32(bot->getClass()), normalized);
        if (handler)
            handler->PSendSysMessage("BotMgr: 机器人“{}”的职业没有可用的{}专精，已拒绝更改职业定位。",
                bot->GetName(), RoleToChineseName(role));
        return;
    }

    if (targetSpec != currentSpec)
        LearnSpecialization(charLowGuid, targetSpec, handler);

    BotAI::SetRole(bot->GetGUID(), role);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr::SetRole: bot '{}' role manually set to {} (guid {}).",
        bot->GetName(), normalized, charLowGuid);
    if (handler)
        handler->PSendSysMessage("BotMgr: 机器人“{}”的职业定位已手动设为{}。", bot->GetName(), RoleToChineseName(role));
}

void BotMgr::CheckRole(ObjectGuid::LowType charLowGuid, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    Player* bot = session ? session->GetPlayer() : nullptr;
    if (!bot)
    {
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return;
    }

    BotRole role = BotAI::GetRole(bot->GetGUID());
    uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    char const* specName = BotAI::GetSpecName(bot->getClass(), activeSpec);

    if (handler)
        handler->PSendSysMessage("BotMgr: 机器人“{}”当前的有效职业定位为{}（专精 {}“{}”）。",
            bot->GetName(), RoleToChineseName(role), activeSpec, specName ? specName : "未知");

    BotAI::ReportSpellbookRoleSignals(bot, handler);
}

void BotMgr::LearnSpecialization(ObjectGuid::LowType charLowGuid, uint32 specId, ChatHandler* handler)
{
    WorldSession* session = FindBotSession(charLowGuid);
    Player* bot = session ? session->GetPlayer() : nullptr;
    if (!bot)
    {
        LOG_INFO("module.coa-playerbots", "BotMgr: LearnSpecialization requested spec {} for guid {}, but there is no active bot session -- dropped.",
            specId, charLowGuid);
        if (handler)
            handler->PSendSysMessage(BotStrings::Tr("BotMgr: no active bot session for guid {}."), charLowGuid);
        return;
    }
    LOG_INFO("module.coa-playerbots", "BotMgr: LearnSpecialization guid {} bot '{}' class {} level {} ruleset {} requested spec {} (active spec setting {}).",
        charLowGuid, bot->GetName(), uint32(bot->getClass()), uint32(bot->GetLevel()),
        uint32(BotAI::GetBotRuleset(bot)), specId, bot->GetPlayerSetting("core.ascension_active_spec", 0).value);

    // A Warcraft Reborn class has no CoA specialization to switch: its spec is a talent tree of the free-pick catalog. Setting the
    // spec number and spending the points on that spec's build is the whole switch; the respec of the old build costs gold per
    // talent, so a test bot is given enough first (this command is for GMs and test tooling).
    if (BotAI::GetBotRuleset(bot) == BotAI::BotRuleset::Reborn)
    {
        uint8 const classId = bot->getClass();
        uint32 const maxSpecs = (classId == CLASS_SHAMAN || classId == CLASS_WARLOCK || classId == CLASS_DRUID) ? 4 : 3;
        if (specId < 1 || specId > maxSpecs)
        {
            LOG_INFO("module.coa-playerbots", "BotMgr: LearnSpecialization rejected Reborn spec {} for bot '{}' (class {}, valid 1-{}).",
                specId, bot->GetName(), uint32(classId), maxSpecs);
            if (handler)
                handler->PSendSysMessage("BotMgr: 专精 {} 对机器人“{}”无效（职业 {}，可用专精 1-{}）。",
                    specId, bot->GetName(), uint32(classId), maxSpecs);
            return;
        }
        constexpr uint32 TEST_PURSE = 100000 * GOLD;
        if (bot->GetMoney() < TEST_PURSE)
            bot->SetMoney(TEST_PURSE);
        BotSpawn::ApplyRebornBotSetup(bot, bot->GetLevel(), specId);
        bool const built = BotTalentBuilds::ApplyRebornBuild(bot);
        BotAI::SpellResolver::Invalidate(bot->GetGUID());
        if (handler)
            handler->PSendSysMessage("BotMgr: Reborn 机器人“{}”现已切换至专精 {}（{}）；天赋配置{}。", bot->GetName(), specId,
                BotAI::GetSpecName(classId, specId), built ? "已应用" : "尚未应用（已死亡或正在战斗，维护流程会自动重试）");
        return;
    }

    // Real spec switch -- AscensionClassService::SwitchSpecialization() itself already
    // strips every talent spell belonging to whichever spec was previously active (both
    // paid and automatic) and updates the in-memory active-spec map GetActiveSpecialization()
    // reads, not just the "core.ascension_active_spec" PlayerSetting a raw write here used to
    // leave as the only record of the change. See docs/core-patches.md's "Patch 3".
    // specId == 0 ("shared tree only, no spec chosen yet") is deliberately NOT passed to
    // SwitchSpecialization -- the real function rejects 0 outright (it means "no spec"),
    // and shared-tree (SpecId == 0) entries below don't need an active spec at all to be set.
    if (specId != 0)
    {
        if (!AscensionClassServiceBridge::SwitchSpecialization(bot, specId))
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: 专精 {} 对机器人“{}”无效（职业 {}）。",
                    specId, bot->GetName(), uint32(bot->getClass()));
            LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: SwitchSpecialization rejected spec {} for bot '{}' (class {}).",
                specId, bot->GetName(), uint32(bot->getClass()));
            return;
        }
    }
    else
    {
        // specId == 0 has no real SwitchSpecialization equivalent (the real function
        // rejects 0 outright -- it means "no spec"), so drop any spec-specific talent this
        // bot currently knows by hand here, the same way SwitchSpecialization would for a
        // real respec, and leave the shared tree (handled by SetTalentRank below, which
        // doesn't require an active spec for SpecId == 0 entries) untouched.
        for (AscensionCompatData::CoATalentEntry const& entry : AscensionCompatData::CoATalentEntries)
        {
            if (entry.ClassId != bot->getClass() || entry.SpecId == 0)
                continue;
            for (uint32 spellId : entry.SpellIds)
                if (spellId && bot->HasSpell(spellId))
                    bot->removeSpell(spellId, SPEC_MASK_ALL, false);
        }
    }

    uint32 learned = 0;
    uint32 skipped = 0;
    if (BotTalentBuilds::GetBuild(bot->getClass(), specId))
    {
        BotTalentBuilds::ApplyBuildForLevel(bot, bot->GetLevel());
    }
    else
    {
        for (AscensionCompatData::CoATalentEntry const& entry : AscensionCompatData::CoATalentEntries)
        {
            if (entry.ClassId != bot->getClass())
                continue;
            if (entry.SpecId != 0 && entry.SpecId != specId)
                continue;
            // AECost==0 && TECost==0 entries are "automatic" -- mod-ascension-compat's own
            // SynchronizeProgression grants those itself now that the spec switch above has
            // gone through the real path. We only need to reach the paid ones here.
            if (entry.AECost == 0 && entry.TECost == 0)
                continue;
            if (entry.RequiredLevel > bot->GetLevel() || !entry.SpellCount)
                continue;

            // Set to the entry's highest rank through the real budget-checked path instead
            // of learnSpell()-ing it directly -- a failure here (most commonly: the
            // class/spec talent-point budget is already spent at this level) is expected
            // and just means this bot can't afford every paid entry in the spec yet,
            // exactly like a real player at the same level.
            std::string error;
            if (AscensionClassServiceBridge::SetTalentRank(bot, entry, entry.SpellCount, error))
                ++learned;
            else
                ++skipped;
        }
    }

    char const* specName = BotAI::GetSpecName(bot->getClass(), specId);
    BotRole autoRole = BotAI::GetRoleForClassSpec(bot->getClass(), specId);
    char const* roleStr = RoleToString(autoRole);

    BotAI::SpecStrategyRegistry::ForgetBot(bot->GetGUID());
    BotAI::ActionEvaluator::ClearThrottles(bot->GetGUID());

    if (handler)
        handler->PSendSysMessage("BotMgr: 机器人“{}”为专精 {}“{}”投入了 {} 点天赋（跳过 {} 点，受点数预算或其他限制），判定职业定位为{}。",
            bot->GetName(), specId, specName ? specName : "未知", learned, skipped, RoleToChineseName(autoRole));
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' (class {}) spent {} talent(s), skipped {}, for spec {} '{}' (role: {}).",
        bot->GetName(), uint32(bot->getClass()), learned, skipped, specId, specName ? specName : "unknown", roleStr);
    LOG_INFO("module.coa-playerbots", "BotMgr: LearnSpecialization finished for bot '{}' (class {}): requested spec {} '{}', active spec setting now {}, learned {}, skipped {}.",
        bot->GetName(), uint32(bot->getClass()), specId, specName ? specName : "unknown",
        bot->GetPlayerSetting("core.ascension_active_spec", 0).value, learned, skipped);
}

void BotMgr::QuickFillGroup(Player* commander, ChatHandler* handler)
{
    constexpr uint32 TARGET_TOTAL = 5;
    constexpr uint32 TARGET_TANKS = 1;
    constexpr uint32 TARGET_HEALERS = 1;
    constexpr uint32 TARGET_DPS = 3;

    if (!commander)
        return;

    Group* group = commander->GetGroup();

    // Tally roles already covered by bots currently in the group -- real (non-bot) members
    // are counted toward the group's total size but not toward any specific role bucket:
    // there's no reliable way to infer a real player's role from here, and guessing wrong
    // would under-invite a bucket that's actually still empty.
    uint32 haveTanks = 0, haveHealers = 0, haveDps = 0;
    uint32 currentSize = 1; // just commander, if solo
    if (group)
    {
        currentSize = group->GetMembersCount();
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            Player* member = itr->GetSource();
            if (!member)
                continue;
            if (!sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
                continue; // real player -- see comment above

            switch (BotAI::GetRole(member->GetGUID()))
            {
                case BotRole::Tank:   ++haveTanks;   break;
                case BotRole::Healer: ++haveHealers; break;
                default:              ++haveDps;     break;
            }
        }
    }

    uint32 slotsLeft = (TARGET_TOTAL > currentSize) ? TARGET_TOTAL - currentSize : 0;
    if (!slotsLeft)
    {
        if (handler)
            handler->PSendSysMessage("BotMgr: 队伍已满（{} 名成员）。", currentSize);
        return;
    }

    uint32 needTanks = (haveTanks < TARGET_TANKS) ? TARGET_TANKS - haveTanks : 0;
    uint32 needHealers = (haveHealers < TARGET_HEALERS) ? TARGET_HEALERS - haveHealers : 0;
    uint32 needDps = (haveDps < TARGET_DPS) ? TARGET_DPS - haveDps : 0;

    // Candidate pool: any online bot not already in a group (this one or another), same
    // faction as the commander, still alive. Scored (not filtered) by guild membership and
    // level/gear closeness so the best-fit candidate wins per role, not just the first found.
    std::vector<Player*> pool;
    for (Player* bot : GetOnlineBots())
    {
        if (bot == commander)
            continue; // commander may itself be a tracked bot session (RA/.botcmd testing) -- never a candidate for its own group
        if (bot->GetGroup())
        {
            ReleaseStaleBotOnlyParty(bot);
            if (bot->GetGroup())
                continue;
        }
        if (!bot->IsInWorld() || !bot->IsAlive())
            continue;
        if (bot->GetTeamId() != commander->GetTeamId())
            continue;
        pool.push_back(bot);
    }

    bool commanderInGuild = commander->GetGuildId() != 0;
    float commanderIlvl = commander->GetAverageItemLevel();
    auto isGuildmate = [&](Player* bot) { return commanderInGuild && bot->GetGuildId() == commander->GetGuildId(); };
    auto betterCandidate = [&](Player* a, Player* b)
    {
        bool aGuild = isGuildmate(a), bGuild = isGuildmate(b);
        if (aGuild != bGuild)
            return aGuild; // guildmates always win, regardless of level/ilvl fit
        int32 aLevelDiff = std::abs(int32(a->GetLevel()) - int32(commander->GetLevel()));
        int32 bLevelDiff = std::abs(int32(b->GetLevel()) - int32(commander->GetLevel()));
        if (aLevelDiff != bLevelDiff)
            return aLevelDiff < bLevelDiff;
        return std::abs(a->GetAverageItemLevel() - commanderIlvl) < std::abs(b->GetAverageItemLevel() - commanderIlvl);
    };

    auto pickForRole = [&](BotRole role, uint32 count) -> std::vector<Player*>
    {
        std::vector<Player*> matches;
        for (Player* bot : pool)
            if (BotAI::GetRole(bot->GetGUID()) == role)
                matches.push_back(bot);
        std::sort(matches.begin(), matches.end(), betterCandidate);
        if (matches.size() > count)
            matches.resize(count);
        return matches;
    };

    // Fallback for Tank/Healer specifically: a random population's specs mostly land on Dps
    // (real players mostly play Dps -- see AGENTS.md's Quick Fill entry), so "zero bots
    // currently *are* a tank/healer" is the common case, not a reason to leave the slot empty
    // when a class capable of the role is sitting right there. Matches on class capability
    // (BotAI::FindSpecForRole) rather than current spec.
    auto pickCapableForRole = [&](BotRole role, uint32 count) -> std::vector<Player*>
    {
        std::vector<Player*> matches;
        for (Player* bot : pool)
            if (BotAI::FindSpecForRole(bot->getClass(), role) != 0)
                matches.push_back(bot);
        std::sort(matches.begin(), matches.end(), betterCandidate);
        if (matches.size() > count)
            matches.resize(count);
        return matches;
    };

    std::vector<Player*> selected;
    auto takeUpTo = [&](BotRole role, uint32& need)
    {
        if (!need || !slotsLeft)
            return;
        uint32 want = std::min(need, slotsLeft);
        std::vector<Player*> picked = pickForRole(role, want);
        for (Player* bot : picked)
        {
            selected.push_back(bot);
            // Remove from pool so a later role bucket can't also claim this bot.
            pool.erase(std::remove(pool.begin(), pool.end(), bot), pool.end());
        }
        need -= uint32(picked.size());
        slotsLeft -= uint32(picked.size());

        if (!need || !slotsLeft || role == BotRole::Dps)
            return; // every class is Dps-capable -- a Dps shortfall means the pool is just empty

        want = std::min(need, slotsLeft);
        std::vector<Player*> converted = pickCapableForRole(role, want);
        for (Player* bot : converted)
        {
            uint32 currentSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
            uint32 targetSpec = BotAI::FindSpecForRole(bot->getClass(), role, currentSpec);
            if (targetSpec != currentSpec)
                LearnSpecialization(bot->GetGUID().GetCounter(), targetSpec, nullptr);
            BotAI::SetRole(bot->GetGUID(), role);
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr::QuickFillGroup: switched '{}' to {} (spec {}) to fill an empty slot.",
                bot->GetName(), RoleToString(role), targetSpec);
            selected.push_back(bot);
            pool.erase(std::remove(pool.begin(), pool.end(), bot), pool.end());
        }
        need -= uint32(converted.size());
        slotsLeft -= uint32(converted.size());
    };

    takeUpTo(BotRole::Tank, needTanks);
    takeUpTo(BotRole::Healer, needHealers);
    takeUpTo(BotRole::Dps, needDps);

    for (Player* bot : selected)
    {
        WorldPacket packet;
        packet << bot->GetName();
        packet << uint32(0);
        commander->GetSession()->HandleGroupInviteOpcode(packet);
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr::QuickFillGroup: '{}' invited bot '{}' (role {}).",
            commander->GetName(), bot->GetName(), RoleToString(BotAI::GetRole(bot->GetGUID())));
    }

    if (handler)
    {
        if (selected.empty())
            handler->PSendSysMessage("BotMgr: 快速补员未找到仍缺职业定位的合适机器人。");
        else
            handler->PSendSysMessage("BotMgr: 快速补员已邀请 {} 个机器人。", uint32(selected.size()));
    }
}

void BotMgr::InviteBotForRole(Player* commander, BotRole role, ChatHandler* handler)
{
    if (!commander)
        return;

    if (Group* group = commander->GetGroup(); group && group->IsFull())
    {
        if (handler)
            handler->SendSysMessage("BotMgr: 你的队伍已满。");
        return;
    }

    std::vector<Player*> pool;
    for (Player* bot : GetOnlineBots())
    {
        if (bot == commander)
            continue;
        if (bot->GetGroup())
        {
            ReleaseStaleBotOnlyParty(bot);
            if (bot->GetGroup())
                continue;
        }
        if (!bot->IsInWorld() || !bot->IsAlive())
            continue;
        if (bot->GetTeamId() != commander->GetTeamId())
            continue;
        pool.push_back(bot);
    }

    bool const commanderInGuild = commander->GetGuildId() != 0;
    float const commanderIlvl = commander->GetAverageItemLevel();
    auto isGuildmate = [&](Player* bot) { return commanderInGuild && bot->GetGuildId() == commander->GetGuildId(); };
    auto better = [&](Player* a, Player* b)
    {
        bool aGuild = isGuildmate(a), bGuild = isGuildmate(b);
        if (aGuild != bGuild)
            return aGuild;
        int32 aLevelDiff = std::abs(int32(a->GetLevel()) - int32(commander->GetLevel()));
        int32 bLevelDiff = std::abs(int32(b->GetLevel()) - int32(commander->GetLevel()));
        if (aLevelDiff != bLevelDiff)
            return aLevelDiff < bLevelDiff;
        return std::abs(a->GetAverageItemLevel() - commanderIlvl) < std::abs(b->GetAverageItemLevel() - commanderIlvl);
    };

    // First choice: a bot that already plays the role. Second: a bot whose class can (Dps: every class can).
    Player* chosen = nullptr;
    for (Player* bot : pool)
        if (BotAI::GetRole(bot->GetGUID()) == role && (!chosen || better(bot, chosen)))
            chosen = bot;
    bool converted = false;
    if (!chosen && role != BotRole::Dps)
    {
        for (Player* bot : pool)
            if (BotAI::FindSpecForRole(bot->getClass(), role) != 0 && (!chosen || better(bot, chosen)))
                chosen = bot;
        converted = chosen != nullptr;
    }

    if (!chosen)
    {
        if (handler)
            handler->PSendSysMessage("BotMgr: 你所在阵营没有在线的空闲{}机器人。", RoleToChineseName(role));
        return;
    }

    if (converted)
    {
        uint32 currentSpec = chosen->GetPlayerSetting("core.ascension_active_spec", 0).value;
        uint32 targetSpec = BotAI::FindSpecForRole(chosen->getClass(), role, currentSpec);
        if (targetSpec != currentSpec)
            LearnSpecialization(chosen->GetGUID().GetCounter(), targetSpec, nullptr);
        BotAI::SetRole(chosen->GetGUID(), role);
    }

    WorldPacket packet;
    packet << chosen->GetName();
    packet << uint32(0);
    commander->GetSession()->HandleGroupInviteOpcode(packet);
    if (handler)
        handler->PSendSysMessage("BotMgr: 已邀请 {}（{}）。", chosen->GetName(), RoleToChineseName(role));
}

std::vector<std::string> BotMgr::GetBotList(Player* commander, BotListQuery const& query) const
{
    std::vector<std::string> lines;
    if (!commander)
        return lines;

    auto lower = [](std::string s)
    {
        for (char& ch : s)
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    std::string const nameFilter = lower(query.name);
    uint32 const guildId = commander->GetGuildId();

    std::vector<Player*> matches;
    for (Player* bot : GetOnlineBots())
    {
        // Listing only: stale-party cleanup happens where an invite actually picks a bot
        // (InviteBotForRole/QuickFillGroup), not in this const, side-effect-free query.
        if (bot == commander || bot->GetGroup() || !bot->IsInWorld() || bot->GetTeamId() != commander->GetTeamId())
            continue;
        if (query.classId && bot->getClass() != query.classId)
            continue;
        if (bot->GetLevel() < query.minLevel || bot->GetLevel() > query.maxLevel)
            continue;
        if (query.guildOnly && (!guildId || bot->GetGuildId() != guildId))
            continue;
        if (query.role >= 0 && BotAI::GetRole(bot->GetGUID()) != BotRole(query.role))
            continue;
        if (!nameFilter.empty() && lower(bot->GetName()).find(nameFilter) == std::string::npos)
            continue;
        matches.push_back(bot);
    }

    // Guildmates first, then the highest level, then by name.
    std::sort(matches.begin(), matches.end(), [&](Player* a, Player* b)
    {
        bool aGuild = guildId && a->GetGuildId() == guildId, bGuild = guildId && b->GetGuildId() == guildId;
        if (aGuild != bGuild)
            return aGuild;
        if (a->GetLevel() != b->GetLevel())
            return a->GetLevel() > b->GetLevel();
        return a->GetName() < b->GetName();
    });

    constexpr size_t PAGE_SIZE = 24;
    size_t const pages = std::max<size_t>(1, (matches.size() + PAGE_SIZE - 1) / PAGE_SIZE);
    size_t const page = std::min<size_t>(query.page, pages - 1);
    lines.push_back("BOTPAGE:" + std::to_string(page) + ":" + std::to_string(matches.size()) + ":" + std::to_string(pages));

    constexpr size_t BUDGET = 200;
    std::string body;
    auto flush = [&]()
    {
        if (!body.empty())
            lines.push_back("BOTS:" + body);
        body.clear();
    };
    for (size_t i = page * PAGE_SIZE; i < matches.size() && i < (page + 1) * PAGE_SIZE; ++i)
    {
        Player* bot = matches[i];
        std::string name;
        for (char ch : bot->GetName())
            name.push_back(ch == ':' || ch == '|' || ch == ',' ? ' ' : ch);
        std::string className;
        if (ChrClassesEntry const* classEntry = sChrClassesStore.LookupEntry(bot->getClass()))
            for (char ch : std::string(classEntry->name[0] ? classEntry->name[0] : ""))
                className.push_back(ch == ':' || ch == '|' || ch == ',' ? ' ' : ch);
        std::string const piece = std::to_string(bot->GetGUID().GetCounter()) + "," + name + "," + std::to_string(uint32(bot->getClass())) + "," +
            std::to_string(uint32(bot->GetLevel())) + "," + RoleToString(BotAI::GetRole(bot->GetGUID())) + "," + ((guildId && bot->GetGuildId() == guildId) ? "1" : "0") + "," + className;
        if (!body.empty() && body.size() + 1 + piece.size() > BUDGET)
            flush();
        if (!body.empty())
            body += "|";
        body += piece;
    }
    flush();
    return lines;
}

void BotMgr::InviteBotToGroup(Player* commander, ObjectGuid::LowType botGuid, ChatHandler* handler)
{
    Player* bot = commander ? FindBotPlayer(botGuid) : nullptr;
    if (!bot || bot == commander || bot->GetGroup() || bot->GetTeamId() != commander->GetTeamId())
    {
        if (handler)
            handler->SendSysMessage("BotMgr: 该机器人已不可用。");
        return;
    }
    if (Group* group = commander->GetGroup(); group && group->IsFull())
    {
        if (handler)
            handler->SendSysMessage("BotMgr: 你的队伍已满。");
        return;
    }
    WorldPacket packet;
    packet << bot->GetName();
    packet << uint32(0);
    commander->GetSession()->HandleGroupInviteOpcode(packet);
}

void BotMgr::InviteBotToGuild(Player* commander, ObjectGuid::LowType botGuid, ChatHandler* handler)
{
    Player* bot = commander ? FindBotPlayer(botGuid) : nullptr;
    Guild* guild = commander ? commander->GetGuild() : nullptr;
    if (!bot || !guild || bot->GetGuildId() || bot->GetGuildIdInvited() || bot->GetTeamId() != commander->GetTeamId())
    {
        if (handler)
            handler->SendSysMessage("BotMgr: 无法邀请该机器人加入你的公会。");
        return;
    }
    // The guild's own check of the commander's invite right runs inside; a bot joins as soon as it is invited.
    guild->HandleInviteMember(commander->GetSession(), bot->GetName());
    if (bot->GetGuildIdInvited())
        if (WorldSession* session = FindBotSession(botGuid))
            DoAcceptGuildInvite(session);
}

void BotMgr::SetAutoDungeonMode(ObjectGuid leaderGuid, bool enabled)
{
    if (enabled)
        _autoDungeonLeaders.insert(leaderGuid);
    else
    {
        _autoDungeonLeaders.erase(leaderGuid);
        _clearedBosses.erase(leaderGuid);
    }
}

bool BotMgr::IsAutoDungeonModeEnabled(ObjectGuid leaderGuid) const
{
    return _autoDungeonLeaders.count(leaderGuid) != 0;
}

void BotMgr::MarkBossCleared(ObjectGuid leaderGuid, uint32 bossEntry)
{
    _clearedBosses[leaderGuid].insert(bossEntry);
}

void BotMgr::PostKillEvent(KillEvent const& event)
{
    std::lock_guard<std::mutex> guard(_killEventLock);
    // A bot-less server never drains this, so keep it bounded.
    if (_killEvents.size() < 4096)
        _killEvents.push_back(event);
}

void BotMgr::ProcessKillEvents()
{
    std::vector<KillEvent> events;
    {
        std::lock_guard<std::mutex> guard(_killEventLock);
        if (_killEvents.empty())
            return;
        events.swap(_killEvents);
    }

    for (KillEvent const& event : events)
    {
        if (event.bossEntry)
            MarkBossCleared(event.bossLeader, event.bossEntry);

        if (_botSessions.empty())
            continue;

        if (event.victim.IsPlayer())
        {
            WorldEncounterDirector::OnPvPKill(event.killer, event.victim);
            continue;
        }

        if (Player* killer = ObjectAccessor::FindPlayer(event.killer))
            BotAI::EnqueuePendingLoot(killer, event.victim);
    }
}

bool BotMgr::IsBossCleared(ObjectGuid leaderGuid, uint32 bossEntry) const
{
    auto itr = _clearedBosses.find(leaderGuid);
    if (itr != _clearedBosses.end())
        return itr->second.count(bossEntry) != 0;
    return false;
}

void BotMgr::ClearBosses(ObjectGuid leaderGuid)
{
    _clearedBosses.erase(leaderGuid);
}

void BotMgr::SetGroupFormation(ObjectGuid leaderGuid, BotGroupFormation formation)
{
    _groupFormations[leaderGuid] = formation;
}

BotGroupFormation BotMgr::GetGroupFormation(ObjectGuid leaderGuid) const
{
    auto itr = _groupFormations.find(leaderGuid);
    if (itr != _groupFormations.end())
        return itr->second;
    return BotGroupFormation::RoleBased;
}

void BotMgr::TeleportBotsToPlayer(Player* commander, ChatHandler* handler)
{
    if (!commander)
        return;

    if (commander->IsInCombat())
    {
        if (handler)
            handler->SendSysMessage("BotMgr: 战斗中无法将机器人传送到你身边。");
        return;
    }

    Group* group = commander->GetGroup();
    if (!group)
    {
        if (handler)
            handler->SendSysMessage("BotMgr: 你不在队伍中。");
        return;
    }

    constexpr float ALREADY_HERE_DIST = 5.0f;
    uint32 teleported = 0;
    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (!member || member == commander)
            continue;
        if (!FindBotPlayer(member->GetGUID().GetCounter()))
            continue;

        if (member->IsInCombat())
            continue;

        if (member->GetMap() == commander->GetMap() && member->GetDistance(commander) < ALREADY_HERE_DIST)
            continue;

        member->TeleportTo(commander->GetWorldLocation());
        _pendingTeleportAck.push_back(member->GetSession());
        ++teleported;
    }

    LOG_INFO("module.coa-playerbots", "BotMgr::TeleportBotsToPlayer: '{}' brought {} bot(s) to their location.",
        commander->GetName(), teleported);

    if (handler)
    {
        if (teleported)
            handler->PSendSysMessage("BotMgr: 正在将 {} 个机器人传送到你身边。", teleported);
        else
            handler->SendSysMessage("BotMgr: 没有需要传送的机器人。");
    }
}

namespace
{
struct GearTypeSkill
{
    uint32 subclass;
    uint32 skill;
};

constexpr GearTypeSkill ARMOR_SKILLS[4] = {
    { ITEM_SUBCLASS_ARMOR_CLOTH,   SKILL_CLOTH },
    { ITEM_SUBCLASS_ARMOR_LEATHER, SKILL_LEATHER },
    { ITEM_SUBCLASS_ARMOR_MAIL,    SKILL_MAIL },
    { ITEM_SUBCLASS_ARMOR_PLATE,   SKILL_PLATE_MAIL },
};

constexpr GearTypeSkill WEAPON_SKILLS[6] = {
    { ITEM_SUBCLASS_WEAPON_SWORD, SKILL_SWORDS },
    { ITEM_SUBCLASS_WEAPON_MACE,  SKILL_MACES },
    { ITEM_SUBCLASS_WEAPON_AXE,   SKILL_AXES },
    { ITEM_SUBCLASS_WEAPON_FIST,  SKILL_FIST_WEAPONS },
    { ITEM_SUBCLASS_WEAPON_DAGGER,SKILL_DAGGERS },
    { ITEM_SUBCLASS_WEAPON_STAFF, SKILL_STAVES },
};
}

uint32 BotMgr::GetGearPreference(Player* bot, bool weapon) const
{
    if (!bot)
        return 0;
    char const* key = weapon ? "coa.gear_pref_weapon" : "coa.gear_pref_armor";
    return bot->GetPlayerSetting(key, 0).value;
}

void BotMgr::SetGearPreference(Player* bot, bool weapon, uint32 subclass, bool automatic)
{
    if (!bot)
        return;
    char const* key = weapon ? "coa.gear_pref_weapon" : "coa.gear_pref_armor";
    bot->UpdatePlayerSetting(key, 0, automatic ? 0 : (weapon ? subclass + 1 : subclass));
}

std::vector<uint32> BotMgr::GetLegalArmorSubclasses(Player* bot) const
{
    std::vector<uint32> legal;
    if (!bot)
        return legal;
    for (GearTypeSkill const& type : ARMOR_SKILLS)
        if (bot->GetSkillValue(type.skill) > 0)
            legal.push_back(type.subclass);
    return legal;
}

std::vector<uint32> BotMgr::GetLegalWeaponSubclasses(Player* bot) const
{
    std::vector<uint32> legal;
    if (!bot)
        return legal;
    for (GearTypeSkill const& type : WEAPON_SKILLS)
        if (bot->GetSkillValue(type.skill) > 0)
            legal.push_back(type.subclass);
    return legal;
}

// Subclass preference only: TryEquipBestOf already validates equip legality against the real
// destination slot (CanEquipNewItem below), and the shared MatchesGearPreference pre-checks it against
// slot 0, which rejects every armour piece that is not a head piece.
bool BotMgr::MatchesGearPreferenceOnly(Player* bot, uint32 itemEntry) const
{
    if (!bot)
        return true;

    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemEntry);
    if (!proto)
        return true;

    bool isBasicArmor = proto->Class == ITEM_CLASS_ARMOR &&
        (proto->SubClass == ITEM_SUBCLASS_ARMOR_CLOTH || proto->SubClass == ITEM_SUBCLASS_ARMOR_LEATHER ||
         proto->SubClass == ITEM_SUBCLASS_ARMOR_MAIL || proto->SubClass == ITEM_SUBCLASS_ARMOR_PLATE);
    bool isBasicWeapon = proto->Class == ITEM_CLASS_WEAPON &&
        (proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD || proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
         proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE || proto->SubClass == ITEM_SUBCLASS_WEAPON_FIST ||
         proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER || proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF);
    if (!isBasicArmor && !isBasicWeapon)
        return true;

    if (isBasicArmor)
    {
        uint32 pref = GetGearPreference(bot, false);
        return pref == 0 || proto->SubClass == pref;
    }

    uint32 pref = GetGearPreference(bot, true);
    return pref == 0 || proto->SubClass + 1 == pref;
}

bool BotMgr::MatchesGearPreference(Player* bot, uint32 itemEntry) const
{
    if (!bot)
        return true;

    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemEntry);
    if (!proto)
        return true;

    bool isBasicArmor = proto->Class == ITEM_CLASS_ARMOR &&
        (proto->SubClass == ITEM_SUBCLASS_ARMOR_CLOTH || proto->SubClass == ITEM_SUBCLASS_ARMOR_LEATHER ||
         proto->SubClass == ITEM_SUBCLASS_ARMOR_MAIL || proto->SubClass == ITEM_SUBCLASS_ARMOR_PLATE);
    bool isBasicWeapon = proto->Class == ITEM_CLASS_WEAPON &&
        (proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD || proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
         proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE || proto->SubClass == ITEM_SUBCLASS_WEAPON_FIST ||
         proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER || proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF);
    if (!isBasicArmor && !isBasicWeapon)
        return true;

    uint16 dest = 0;
    if (bot->CanEquipNewItem(NULL_SLOT, dest, itemEntry, true) != EQUIP_ERR_OK)
        return false;

    if (isBasicArmor)
    {
        uint32 pref = GetGearPreference(bot, false);
        if (pref == 0)
            return true;
        return proto->SubClass == pref;
    }

    uint32 pref = GetGearPreference(bot, true);
    if (pref == 0)
        return true;
    return proto->SubClass + 1 == pref;
}

std::vector<std::string> BotMgr::GetEquippedGearInfo(Player* bot) const
{
    std::vector<std::string> lines;
    if (!bot)
        return lines;

    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        if (slot == EQUIPMENT_SLOT_BODY || slot == EQUIPMENT_SLOT_TABARD)
            continue;

        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!item)
            continue;

        ItemTemplate const* proto = item->GetTemplate();
        std::string name = proto ? proto->Name1 : ("item " + std::to_string(item->GetEntry()));
        lines.push_back("GEAR:" + std::to_string(bot->GetGUID().GetCounter()) + ":" + std::to_string(uint32(slot)) +
            ":" + std::to_string(item->GetEntry()) + ":" + name + ":" +
            std::to_string(proto ? proto->ItemLevel : 0));
    }
    return lines;
}

void BotMgr::RestoreGroupBotsOnLogin(Player* player)
{
    if (!BotsEnabled() || !player || FindBotPlayer(player->GetGUID().GetCounter()))
        return; // only for a real player's own login -- a bot's login already got here via whichever real player's own restore pass spawned it

    Group* group = player->GetGroup();
    if (!group)
        return;

    // GetMemberSlots() (not the online-only GroupReference list) so offline bots -- the
    // whole point of this -- are actually seen.
    for (Group::MemberSlot const& slot : group->GetMemberSlots())
    {
        if (slot.guid == player->GetGUID())
            continue;
        if (ObjectAccessor::FindPlayer(slot.guid))
            continue; // already online (bot or real player) -- Player::_LoadGroup already reattached it if it's a bot

        uint32 accountId = sCharacterCache->GetCharacterAccountIdByGuid(slot.guid);
        if (!IsBotAccountId(accountId))
            continue; // never auto-log-in a real player's other character just because it's grouped with us

        LOG_INFO("module.coa-playerbots", "BotMgr: auto-respawning bot '{}' to restore '{}''s pre-restart group.",
            slot.name, player->GetName());
        // Re-spawning a companion into the group it belongs to means its party never ended; a clock
        // left over from before the restart must not recycle it again.
        ForgetPoolClock(slot.guid);
        SpawnBot(slot.guid.GetCounter(), nullptr);
    }
}

void BotMgr::GearUpBot(Player* bot, ChatHandler* handler)
{
    if (!bot)
        return;

    BotSpawn::RepairGear(bot);
    if (handler)
        handler->PSendSysMessage(BotStrings::Tr("Bot gear: repaired '{}' using level-appropriate equipment."), bot->GetName());
}

void BotMgr::DoRollGreed(WorldSession* session, Roll* roll)
{
    // HandleLootRoll reads itemGUID/itemSlot/rollType then calls Group::CountRollVote,
    // which does the real vote bookkeeping and broadcasts the update via SendLootRoll
    // (already null-socket-tolerant). Same "build the real packet, call the real
    // handler" pattern as DoAcceptInvite/login.
    WorldPacket packet;
    packet << roll->itemGUID;
    packet << uint32(roll->itemSlot);
    packet << uint8(ROLL_GREED);
    session->HandleLootRoll(packet);
}

void BotMgr::DoRollPass(WorldSession* session, Roll* roll)
{
    WorldPacket packet;
    packet << roll->itemGUID;
    packet << uint32(roll->itemSlot);
    packet << uint8(ROLL_PASS);
    session->HandleLootRoll(packet);
}

// Extra SQL for the auto-login candidate query: the optional custom-race filter plus the classes
// that must never be logged in (AiPlayerbot.ExcludedBotClasses / CoaBots.ExcludedBotClasses).
static std::string AutoLoginExtraFilters()
{
    std::string filters = CustomRacesOff() ? " AND c.race BETWEEN 1 AND 11" : "";
    std::string const excluded = BotClassPool::ToSqlList(BotClassPool::Merge(
        sConfigMgr->GetOption<std::string>("AiPlayerbot.ExcludedBotClasses", ""),
        sConfigMgr->GetOption<std::string>("CoaBots.ExcludedBotClasses", "")));
    if (!excluded.empty())
        filters += Acore::StringFormat(" AND c.class NOT IN ({})", excluded);
    return filters;
}

uint32 BotMgr::QueueAllBotsForAutoLogin(uint32 maxCountOverride)
{
    uint32 maxBots = maxCountOverride > 0
        ? maxCountOverride
        : sConfigMgr->GetOption<uint32>("CoaBots.AutoLogin.MaxCount", 50);

    std::vector<uint32> const accountIds = GetRegisteredBotAccountIds();
    if (accountIds.empty())
    {
        LOG_INFO("module.coa-playerbots", "BotMgr: auto-login found no bot-hosting accounts yet.");
        return 0;
    }

    std::ostringstream accountIdList;
    for (uint32 accountId : accountIds)
        accountIdList << accountId << ",";
    std::string idList = accountIdList.str();
    idList.pop_back();

    // Prioritize bots in guilds or with active gather orders, then other bots
    QueryResult chars = CharacterDatabase.Query(
        "SELECT c.guid FROM characters c "
        "LEFT JOIN guild_member gm ON c.guid = gm.guid "
        "LEFT JOIN mod_coa_bot_guild_gather_orders go ON c.guid = go.bot_guid "
        "WHERE c.account IN ({}){} "
        "ORDER BY (gm.guildid IS NOT NULL OR go.bot_guid IS NOT NULL) DESC, c.guid ASC",
        idList, AutoLoginExtraFilters()
    );
    if (!chars)
        return 0;

    std::unordered_set<ObjectGuid::LowType> alreadyQueued(
        _pendingAutoLoginQueue.begin(), _pendingAutoLoginQueue.end());

    uint32 queued = 0;
    do
    {
        if (maxBots > 0 && queued >= maxBots)
            break;

        ObjectGuid::LowType guid = (*chars)[0].Get<uint32>();
        if (!FindBotSession(guid) && !alreadyQueued.count(guid))
        {
            _pendingAutoLoginQueue.push_back(guid);
            alreadyQueued.insert(guid);
            ++queued;
        }
    } while (chars->NextRow());

    // ProcessPendingAutoLogin pops from the back, so reverse the queue so that
    // top-priority characters (guild companions, active gatherers) pop first.
    std::reverse(_pendingAutoLoginQueue.begin(), _pendingAutoLoginQueue.end());

    LOG_INFO("module.coa-playerbots", "BotMgr: queued {} bot(s) for gradual auto-login (cap: {}).", queued, maxBots);
    return queued;
}

void BotMgr::StartupAutoLogin()
{
    if (!sConfigMgr->GetOption<bool>("CoaBots.Enable", true))
    {
        LOG_INFO("module.coa-playerbots", "BotMgr: CoaBots.Enable is off -- startup auto-login skipped.");
        return;
    }

    uint32 const registered = static_cast<uint32>(GetRegisteredBotAccountIds().size());
    if (registered == 0)
    {
        // Empty population: seed the configured starter roster through the same gradual
        // spawnrandom path a GM command uses. The seeding queue is drained by Update first;
        // the login queue only starts once every seeded character exists (see Update).
        if (!sConfigMgr->GetOption<bool>("CoaBots.RandomSpawn.OnStartup", true))
        {
            LOG_INFO("module.coa-playerbots", "BotMgr: coa_bot_accounts is empty and CoaBots.RandomSpawn.OnStartup is off -- no companions seeded.");
            return;
        }

        uint32 const seedCount = sConfigMgr->GetOption<uint32>("CoaBots.RandomSpawn.DefaultCount", 50);
        if (seedCount == 0)
        {
            LOG_INFO("module.coa-playerbots", "BotMgr: coa_bot_accounts is empty and CoaBots.RandomSpawn.DefaultCount is 0 -- no companions seeded.");
            return;
        }

        LOG_INFO("module.coa-playerbots", "BotMgr: coa_bot_accounts is empty -- seeding {} companion account(s) via spawnrandom; they will queue for auto-login once created.", seedCount);
        BotSpawn::SpawnRandomBots(seedCount, nullptr);
        _autoLoginAfterRandomSpawn = true;
        return;
    }

    LOG_INFO("module.coa-playerbots", "BotMgr: {} registered companion account(s) found -- queuing their characters for auto-login.", registered);
    QueueAllBotsForAutoLogin();
}

// A player who opens a trade window with a bot gets a bot that takes part: it opens its side, offers nothing and
// accepts once the player has accepted, so items and gold can be handed to a bot. What it receives goes into its
// bags, and the gear-upgrade pass equips anything that is better than what it wears. A window nobody confirms is
// closed after two minutes so the bot does not stay "busy" for everyone else.
void BotMgr::UpdateTrades(uint32 diff)
{
    if (!_tradeEnabled)
    {
        _tradeAgeMs.clear();
        return;
    }

    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot)
            continue;

        TradeData* mine = bot->GetTradeData();
        if (!mine)
        {
            if (!_tradeAgeMs.empty())
                _tradeAgeMs.erase(bot->GetGUID());
            continue;
        }

        Player* other = mine->GetTrader();
        TradeData* theirs = other ? other->GetTradeData() : nullptr;
        if (!theirs)
            continue;

        auto [age, isNew] = _tradeAgeMs.try_emplace(bot->GetGUID(), 0u);
        if (isNew)
        {
            WorldPacket begin(CMSG_BEGIN_TRADE);
            session->HandleBeginTradeOpcode(begin);
            continue;
        }

        age->second += diff;
        if (theirs->IsAccepted() && !mine->IsAccepted())
        {
            WorldPacket accept(CMSG_ACCEPT_TRADE);
            session->HandleAcceptTradeOpcode(accept);
        }
        else if (age->second > 120000)
            bot->TradeCancel(true);
    }
}

namespace
{
    constexpr uint32 BOT_RESURRECT_RETRY_MS = 5000;

    // The first spell a companion knows that actually resurrects a player body. CoA's custom
    // classes keep their own healer kits, so the effect chain is checked instead of a hardcoded
    // spell list.
    uint32 FindResurrectionSpell(Player* bot)
    {
        for (PlayerSpellMap::const_iterator itr = bot->GetSpellMap().begin(); itr != bot->GetSpellMap().end(); ++itr)
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(itr->first);
            if (!info)
                continue;
            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
                if (info->Effects[i].Effect == SPELL_EFFECT_RESURRECT)
                    return itr->first;
        }
        return 0;
    }
}

void BotMgr::UpdateCompanionResurrects(uint32 diff)
{
    static uint32 timer = 0;
    timer += diff;
    if (timer < 1000)
        return;
    timer = 0;

    uint32 const now = getMSTime();
    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->IsInCombat())
            continue;
        if (bot->GetMap() && bot->GetMap()->IsBattlegroundOrArena())
            continue;
        Group* group = bot->GetGroup();
        if (!group)
            continue;

        auto cooldown = _resurrectCooldown.find(bot->GetGUID().GetCounter());
        if (cooldown != _resurrectCooldown.end() && now < cooldown->second)
            continue;

        Player* target = nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == bot || member->IsAlive())
                continue;
            if (member->GetMap() != bot->GetMap())
                continue;
            if (bot->GetDistance(member) > 30.0f)
                continue;
            target = member;
            break;
        }
        if (!target)
            continue;

        uint32 const spellId = _resurrectSpellCache.Resolve(
            bot->GetGUID().GetRawValue(), BotProgression::SpellbookRevision(bot->GetGUID()),
            [bot]() { return FindResurrectionSpell(bot); });
        if (!spellId)
            continue;

        _resurrectCooldown[bot->GetGUID().GetCounter()] = now + BOT_RESURRECT_RETRY_MS;
        bot->CastSpell(target, spellId, true);
        LOG_INFO("module.coa-playerbots", "BotResurrect: '{}' cast {} on '{}'", bot->GetName(), spellId,
                 target->GetName());
        if (target->GetSession() && target->GetSession()->IsBot() && target->isResurrectRequested())
        {
            WorldPacket data(CMSG_RESURRECT_RESPONSE, 12);
            data << target->GetGUID();
            data << uint8(1);
            target->GetSession()->HandleResurrectResponseOpcode(data);
            LOG_INFO("module.coa-playerbots", "BotResurrect: '{}' resurrected '{}' via {}", bot->GetName(),
                     target->GetName(), spellId);
        }
    }
}

bool BotMgr::IsBotPlayer(Player* player) const
{
    if (!player)
        return false;
    WorldSession* session = player->GetSession();
    if (!session)
        return false;
    return session->IsBot() ||
        std::find(_botSessions.begin(), _botSessions.end(), session) != _botSessions.end();
}

bool BotMgr::HasRealPlayerMember(Group* group) const
{
    if (!group)
        return false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->GetSource())
            if (!IsBotPlayer(member))
                return true;
    return false;
}

void BotMgr::SweepBotOnlyGroups()
{
    std::vector<ObjectGuid::LowType> botOnlyGroups;
    for (auto const& itr : sGroupMgr->GetGroupContainer())
    {
        Group* group = itr.second;
        if (!group || group->isBGGroup() || group->isBFGroup() || group->isLFGGroup())
            continue; // battleground/battlefield/dungeon-finder groups have their own lifecycle
        if (group->GetMembersCount() == 0)
            continue;

        bool hasBot = false;
        bool hasRealPlayer = false;
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
        {
            if (BotMgr::IsBotAccountId(sCharacterCache->GetCharacterAccountIdByGuid(slot.guid)))
                hasBot = true;
            else
            {
                hasRealPlayer = true;
                break;
            }
        }

        // Only ever remove a group whose every member is a known companion account. An unknown
        // account counts as a real player here, so a group we cannot classify is left alone.
        if (hasBot && !hasRealPlayer)
            botOnlyGroups.push_back(group->GetGUID().GetCounter());
    }

    for (ObjectGuid::LowType groupId : botOnlyGroups)
    {
        Group* group = sGroupMgr->GetGroupByGUID(groupId);
        if (!group)
            continue;
        LOG_INFO("module.coa-playerbots", "BotMgr: disbanding bot-only group {} (leader {}, {} members) -- companions may not stay grouped without a real player.",
                 groupId, group->GetLeaderGUID().GetCounter(), uint32(group->GetMembersCount()));
        group->Disband();
    }
}

void BotMgr::Update(uint32 diff)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::Manager);

    // A party made of companions alone is never legitimate (see the GroupScript hard guard).
    // Sweep the live group table once a second as the maintenance backstop: this catches groups
    // loaded from the database at startup and anything that reached Group directly, and hands
    // their companions back to the groupless idle pool.
    _botOnlyGroupSweepTimer += diff;
    if (_botOnlyGroupSweepTimer >= 1000)
    {
        _botOnlyGroupSweepTimer = 0;
        SweepBotOnlyGroups();
    }

    if (!BotsEnabled())
    {
        if (!_botSessions.empty() || !_pendingAutoLoginQueue.empty())
            DespawnAllBots();
        return;
    }

    // Readback inspects loaded persistent state before durable gear orders or other maintenance
    // can legitimately change it. Login query callbacks and map updates still run in the core.
    static bool const benchmarkReadback = sConfigMgr->GetOption<bool>("CoaBots.Benchmark.SuspendOnLogin", false);
    if (benchmarkReadback) return;

    static uint32 capCheckTimer = 0;
    capCheckTimer += diff;
    if (capCheckTimer >= 2000)
    {
        capCheckTimer = 0;
        for (WorldSession* session : _botSessions)
            if (ClampBotLevel(session->GetPlayer()))
                break;
        for (WorldSession* session : _botSessions)
            SyncCompanionGroupLevel(session->GetPlayer());
    }

    // Diagnosis-only telemetry (no behavior change): one counter line a minute while a
    // controlled 60 s group fight runs; it is debug level, so the tester sets
    // Logger.module.coa-playerbots to debug and greps "BOT-COUNTERS".
    static uint32 counterLogTimer = 0;
    counterLogTimer += diff;
    if (counterLogTimer >= 60000)
    {
        counterLogTimer = 0;
        LOG_DEBUG("module.coa-playerbots", "{}", BotAI::CombatCounterLine());
    }
    UpdateCompanionResurrects(diff);
    LazyUpdate(diff);
    ProcessKillEvents();
    {
        CoaBotPerf::Scope scope(CoaBotPerf::Metric::ManagerGear);
        BotGear::Update(diff);
    }

    // Must run even with zero bots currently online (e.g. right after a fresh restart, before
    // anything has spawned yet) -- otherwise a `.botcmd spawnrandom` issued at that point would
    // queue a batch that never starts draining until some unrelated bot happens to log in.
    {
        CoaBotPerf::Scope scope(CoaBotPerf::Metric::ManagerPopulation);
        BotSpawn::ProcessPendingRandomBotSpawns(diff);
        BotSpawn::ProcessPendingLeveledBotSpawns(diff);
        BotZoneProgression::ProcessPendingRelocations(diff);

        // StartupAutoLogin seeds a fresh population first; only queue logins once every
        // seeded character exists, so the login queue never references half-created bots.
        if (_autoLoginAfterRandomSpawn && !BotSpawn::HasPendingRandomSpawns())
        {
            _autoLoginAfterRandomSpawn = false;
            QueueAllBotsForAutoLogin();
        }
    }
    {
        CoaBotPerf::Scope scope(CoaBotPerf::Metric::ManagerWorld);
        WorldBrain::GlobalUpdate(diff);
    }
    {
        CoaBotPerf::Scope scope(CoaBotPerf::Metric::ManagerEncounters);
        WorldEncounterDirector::Update(diff);
    }
    CoaBotPerf::Scope sessionMaintenance(CoaBotPerf::Metric::ManagerSessions);

    // See QueueAllBotsForAutoLogin -- gradual login for every known bot character, throttled the
    // same way SpawnRandomBots/SpawnLeveledBots throttle bulk creation (login itself is much
    // lighter -- SpawnBot just queues an async DB query and returns -- so this can run a faster
    // pace than character creation without repeating the earlier crash). Also must run with zero
    // bots online yet, same reasoning as the two calls above.
    if (!_pendingAutoLoginQueue.empty())
    {
        uint32 autoLoginBatchSize = sConfigMgr->GetOption<uint32>("CoaBots.AutoLogin.BatchSize", 10);
        uint32 autoLoginIntervalMs = sConfigMgr->GetOption<uint32>("CoaBots.AutoLogin.BatchIntervalMs", 500);

        if (_autoLoginThrottleMs > diff)
            _autoLoginThrottleMs -= diff;
        else
        {
            _autoLoginThrottleMs = autoLoginIntervalMs;
            uint32 batch = std::min<uint32>(uint32(_pendingAutoLoginQueue.size()), autoLoginBatchSize);
            for (uint32 i = 0; i < batch; ++i)
            {
                SpawnBot(_pendingAutoLoginQueue.back(), nullptr);
                _pendingAutoLoginQueue.pop_back();
            }
            if (_pendingAutoLoginQueue.empty())
            {
                uint32 tanks = 0, healers = 0, dps = 0, other = 0;
                for (Player* onlineBot : GetOnlineBots())
                {
                    if (!onlineBot)
                        continue;
                    switch (BotAI::GetRole(onlineBot->GetGUID()))
                    {
                        case BotRole::Tank:   ++tanks;   break;
                        case BotRole::Healer: ++healers; break;
                        case BotRole::Dps:    ++dps;     break;
                        default:              ++other;   break;
                    }
                }
                LOG_INFO("module.coa-playerbots", "BotMgr: online bot roles: {} total ({} tanks, {} healers, {} dps, {} other).",
                         tanks + healers + dps + other, tanks, healers, dps, other);
                LOG_INFO("module.coa-playerbots", "BotMgr: auto-login queue drained.");
            }
        }
    }

    // Population self-scaling runs whatever the current population is: a server with zero
    // companions online still has to be able to bring the first ones up.
    AdaptiveUpdate(diff);

    if (_botSessions.empty())
        return;

    // Finish any teleport queued on a *previous* tick first, before this tick's
    // invite-check loop below has a chance to queue a fresh one -- that's what
    // gives it the one-tick separation from TeleportTo() it needs (see
    // FinishPendingTeleport's header comment).
    if (!_pendingTeleportAck.empty())
    {
        std::vector<WorldSession*> due;
        due.swap(_pendingTeleportAck);
        for (WorldSession* session : due)
        {
            if (std::find(_botSessions.begin(), _botSessions.end(), session) == _botSessions.end())
                continue;
            FinishPendingTeleport(session);
        }
    }

    // Safety net for teleports nothing explicitly queued an ack for. A spell-driven teleport -- a
    // portal or teleport crystal the ambient layer uses, a hearthstone -- only starts when its cast
    // lands, possibly ticks after whatever triggered it, so the caller cannot queue the ack itself.
    // Without one a null-socket bot stays IsBeingTeleported forever (see FinishPendingTeleport).
    // Queued here it is finished next tick, keeping the one-tick separation that function needs.
    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot || !(bot->IsBeingTeleportedNear() || bot->IsBeingTeleportedFar()))
            continue;
        if (std::find(_pendingTeleportAck.begin(), _pendingTeleportAck.end(), session) == _pendingTeleportAck.end())
            _pendingTeleportAck.push_back(session);
    }

    // See QueueBotGroupLeave, the GroupScript hook and the LFG sweep in BotLfgFill -- a real player
    // leaving/being removed from a group with no other real player left in it, a group disbanding,
    // or a dungeon-finder run that is over means the remaining companions have no one left to
    // command. Each one goes through the real "leave party" call a client's own button triggers
    // (Player::RemoveFromGroup): for an LFG group its own GroupScript does the rest -- leaves LFG,
    // drops the membership and teleports a companion still inside the instance to its entry point
    // -- so no explicit LFG call belongs here. Where the companion goes next depends on where it
    // came from: a fill companion is done with its instance, a player's companion waits out the
    // party-leave delay in the open world before it is recycled.
    if (!_pendingGroupLeaves.empty())
    {
        std::vector<ObjectGuid> due;
        due.swap(_pendingGroupLeaves);
        for (ObjectGuid botGuid : due)
        {
            Player* bot = FindBotPlayer(botGuid.GetCounter());
            if (!bot || CoaTraining::Owns(bot->GetGUID()))
                continue;

            if (Group* group = bot->GetGroup())
            {
                if (group->isLFGGroup())
                    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                        "BotMgr: bot '{}' leaving its dungeon-finder group -- the run is over.", bot->GetName());
                else
                    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                        "BotMgr: bot '{}' leaving its group -- no real player left in it.", bot->GetName());
                bot->RemoveFromGroup(GROUP_REMOVEMETHOD_LEAVE);
            }

            if (GetBotPoolSource(bot) == BotPoolSource::Fill)
                ReleaseBotToPool(bot, "instance or battle over");
            else
                NoteBotLeftGroup(botGuid);
        }
    }

    // Companions that really became groupless a moment ago get their party-leave clock started
    // here, and the ones whose clock ran out go back to the pool.
    UpdatePoolRecycling(diff);

    // Auto-accept: checked every tick, not throttled. A bot with a real Player
    // and a pending group or guild invite accepts it immediately, same as a human would.
    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot)
            continue;

        if (bot->GetGroupInvite())
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: auto-accepting pending group invite for bot '{}'.", bot->GetName());
            DoAcceptInvite(session);
        }

        if (bot->GetGuildIdInvited() && !bot->GetGuildId())
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: auto-accepting pending guild invite for bot '{}' (guild id {}).",
                bot->GetName(), bot->GetGuildIdInvited());
            DoAcceptGuildInvite(session);
        }
    }

    // Stale battleground marks first: a mark whose instance is gone would keep the whole
    // InBattleground() family of gates shut for the rest of the session (see
    // ClearStaleBattlegroundMark).
    for (WorldSession* session : _botSessions)
        ClearStaleBattlegroundMark(session);

    // Cross-map/instance follow: checked every tick, throttled implicitly by
    // TryFollowLeaderAcrossMaps' own early-out once map+instance already match. Keeps a bot
    // with the group leader through dungeon/raid/BG transfers a real client would otherwise
    // have to walk through a portal for.
    for (WorldSession* session : _botSessions)
        TryFollowLeaderAcrossMaps(session);

    // Ghost-stranded-off-corpse-map recovery: see TryReturnGhostToCorpseMap's comment.
    for (WorldSession* session : _botSessions)
        TryReturnGhostToCorpseMap(session);

    // Loot rolls: also checked every tick. Greeds on anything except the 4 basic armor types /
    // 6 basic melee weapon types this bot's class can't wear or doesn't prefer
    // (MatchesGearPreference, see docs/addon-protocol.md's GETGEAR/SETGEARPREF verbs) --
    // everything else (shields/jewelry/ranged weapons/relics/consumables/etc.) still always
    // Greeds, unchanged from before.
    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot)
            continue;

        Group* group = bot->GetGroup();
        if (!group)
            continue;

        for (Roll* roll : group->GetRolls())
        {
            auto voteItr = roll->playerVote.find(bot->GetGUID());
            if (voteItr != roll->playerVote.end() && voteItr->second == NOT_EMITED_YET)
            {
                if (MatchesGearPreference(bot, roll->itemid))
                {
                    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' rolling Greed on item {} (slot {}).",
                        bot->GetName(), roll->itemid, roll->itemSlot);
                    DoRollGreed(session, roll);
                }
                else
                {
                    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' rolling Pass on item {} (slot {}) -- wrong armor/weapon type for its class/preference.",
                        bot->GetName(), roll->itemid, roll->itemSlot);
                    DoRollPass(session, roll);
                }
            }
        }
    }

    // Combat AI: chase/engage/cast for every active bot. See BotAI.cpp for why this is a
    // generic, class-agnostic "press known offensive spells" engine rather than a
    // hand-tuned per-class rotation.
    //
    // A bot does not need to think thirty times a second: a decision every 100 ms while it fights, follows a
    // group or sits in a battleground, and every 250 ms while it wanders alone, is indistinguishable in play and
    // costs a fraction of the world thread (a thousand bots made this loop most of the tick). The time a bot waited
    // is handed to the AI as its `diff`, so every timer inside it keeps running at the right speed, and the first
    // decision of each bot is offset by its guid so they do not all think on the same tick.
    BotAddonChat::ProcessPendingQueries();
    sessionMaintenance.Stop();
    static bool humanLikeEnabled = false;
    static uint32 humanLikeAmbientIntervalMs = 3000;
    static uint32 humanLikeAmbientBudgetPerTick = 64;
    static uint32 humanLikeAmbientMinBudgetPerTick = 8;
    static uint32 humanLikeAmbientTargetWorkUs = 1500;
    static uint32 humanLikeMetricsLogIntervalMs = 60000;
    static uint32 humanLikeMetricsLogAgeMs = 0;
    static bool humanLikeMetricsLogEnabled = false;
    static uint64 humanLikeLoopAverageUs = 0;
    static HumanLike::AdaptiveBudgetController humanLikeAdaptiveBudget(8, 64, 1500);
    _aiConfigAgeMs += diff;
    if (_aiConfigAgeMs >= 10000)
    {
        _aiConfigAgeMs = 0;
        _aiCombatIntervalMs = sConfigMgr->GetOption<uint32>("CoaBots.AI.CombatIntervalMs", 100);
        _aiIdleIntervalMs = sConfigMgr->GetOption<uint32>("CoaBots.AI.IdleIntervalMs", 250);
        _tradeEnabled = sConfigMgr->GetOption<bool>("CoaBots.Trade.Enable", true);
        _autoLootInGroup = sConfigMgr->GetOption<bool>("CoaBots.Loot.AutoLootInGroup", false);
        humanLikeEnabled = sConfigMgr->GetOption<bool>("CoaBots.HumanLike.Enable", false);
        humanLikeAmbientIntervalMs = std::clamp<uint32>(
            sConfigMgr->GetOption<uint32>("CoaBots.HumanLike.AmbientIntervalMs", 3000), 1000, 30000);
        humanLikeAmbientBudgetPerTick = std::clamp<uint32>(
            sConfigMgr->GetOption<uint32>("CoaBots.HumanLike.AmbientBudgetPerTick", 64), 1, 512);
        humanLikeAmbientMinBudgetPerTick = std::clamp<uint32>(
            sConfigMgr->GetOption<uint32>("CoaBots.HumanLike.AmbientMinBudgetPerTick", 8), 1,
            humanLikeAmbientBudgetPerTick);
        humanLikeAmbientTargetWorkUs = std::clamp<uint32>(
            sConfigMgr->GetOption<uint32>("CoaBots.HumanLike.AmbientTargetWorkUs", 1500), 100, 10000);
        humanLikeMetricsLogIntervalMs = std::clamp<uint32>(
            sConfigMgr->GetOption<uint32>("CoaBots.HumanLike.MetricsLogIntervalMs", 60000), 10000, 600000);
        humanLikeMetricsLogEnabled = sConfigMgr->GetOption<bool>("CoaBots.HumanLike.MetricsLogEnable", false);
        humanLikeAdaptiveBudget.Configure(
            humanLikeAmbientMinBudgetPerTick, humanLikeAmbientBudgetPerTick, humanLikeAmbientTargetWorkUs);
    }
    {
        CoaBotPerf::Scope scope(CoaBotPerf::Metric::ManagerTrades);
        UpdateTrades(diff);
    }
    {
        CoaBotPerf::Scope scope(CoaBotPerf::Metric::Economy);
        BotEconomy::Update(diff, _botSessions);
    }
    CoaBotPerf::Gauge("sessions", _botSessions.size());
    uint32 const combatIntervalMs = _aiCombatIntervalMs;
    uint32 const idleIntervalMs = _aiIdleIntervalMs;
    uint64 const humanLikeNowMs = static_cast<uint64>(GameTime::GetGameTimeMS().count());
    HumanLike::DecisionScheduler& humanLikeScheduler = HumanLike::GlobalDecisionScheduler();
    if (humanLikeEnabled)
    {
        for (WorldSession* session : _botSessions)
        {
            Player* bot = session->GetPlayer();
            if (!bot)
                continue;

            uint64 const botGuid = bot->GetGUID().GetCounter();
            if (!humanLikeScheduler.HasPending(botGuid, HumanLike::WorkKind::AmbientActivity) &&
                !humanLikeScheduler.IsReady(botGuid, HumanLike::WorkKind::AmbientActivity))
            {
                uint64 const jitter = botGuid % std::max<uint32>(1, humanLikeAmbientIntervalMs / 5);
                humanLikeScheduler.Schedule(
                    botGuid,
                    HumanLike::WorkKind::AmbientActivity,
                    HumanLike::WorkPriority::AmbientLife,
                    humanLikeNowMs + humanLikeAmbientIntervalMs + jitter);
            }
        }
    }
    auto const humanLikeLoopStart = std::chrono::steady_clock::now();
    if (CoaBotScheduling::Enabled())
        CoaBotScheduling::Update(_botSessions, [](Player* bot, uint32 elapsed) {
            bool const allowNewAmbientWork = !humanLikeEnabled || HumanLike::GlobalDecisionScheduler().ConsumeReady(
                bot->GetGUID().GetCounter(), HumanLike::WorkKind::AmbientActivity);
            BotAI::Update(bot, elapsed, allowNewAmbientWork);
        });
    else
    {
        struct ReadyUpdate
        {
            ObjectGuid guid;
            uint32 elapsed, interval;
            bool background;
            CoaBotScheduling::WorkOrder workOrder;
        };
        std::vector<ReadyUpdate> ready;
        for (WorldSession* session : _botSessions)
        {
            Player* bot = session->GetPlayer();
            if (!bot)
                continue;

            uint32 const interval = (bot->IsInCombat() || bot->GetGroup() || bot->InBattleground()) ? combatIntervalMs : idleIntervalMs;
            auto [waiting, isNew] = _aiWaitMs.try_emplace(bot->GetGUID(), 0u);
            if (isNew && interval)
                waiting->second = uint32(bot->GetGUID().GetCounter() * 37u) % interval;
            waiting->second += diff;
            if (waiting->second < interval)
                continue;

            uint32 const elapsed = waiting->second;
            waiting->second = 0;
            if (CoaBotScheduling::BudgetsEnabled())
                ready.push_back({bot->GetGUID(), elapsed, interval, !bot->IsInCombat() && !CoaBotScheduling::Protected(bot),
                                 CoaBotScheduling::PendingWorkOrder(bot->GetGUID())});
            else
            {
                bool const allowNewAmbientWork = !humanLikeEnabled || HumanLike::GlobalDecisionScheduler().ConsumeReady(
                    bot->GetGUID().GetCounter(), HumanLike::WorkKind::AmbientActivity);
                BotAI::Update(bot, elapsed, allowNewAmbientWork);
            }
        }
        std::stable_sort(ready.begin(), ready.end(), [](ReadyUpdate const& a, ReadyUpdate const& b)
        {
            return std::tie(a.background, a.workOrder) < std::tie(b.background, b.workOrder);
        });
        for (auto const& update : ready)
            if (Player* bot = ObjectAccessor::FindPlayer(update.guid))
            {
                if (!update.background) CoaBotScheduling::CancelWork(bot->GetGUID());
                bool const allowNewAmbientWork = !humanLikeEnabled || HumanLike::GlobalDecisionScheduler().ConsumeReady(
                    bot->GetGUID().GetCounter(), HumanLike::WorkKind::AmbientActivity);
                BotAI::Update(bot, update.elapsed, allowNewAmbientWork);
                CoaBotScheduling::DeferWorkFor(bot->GetGUID(), update.interval);
            }
    }
    auto const humanLikeLoopEnd = std::chrono::steady_clock::now();
    uint64 const humanLikeLoopWorkUs = static_cast<uint64>(
        std::chrono::duration_cast<std::chrono::microseconds>(humanLikeLoopEnd - humanLikeLoopStart).count());
    humanLikeLoopAverageUs = humanLikeLoopAverageUs ? (humanLikeLoopAverageUs * 7 + humanLikeLoopWorkUs) / 8
                                                   : humanLikeLoopWorkUs;
    std::size_t const humanLikeDueDepth = humanLikeScheduler.DueCount(humanLikeNowMs);
    if (humanLikeEnabled)
    {
        humanLikeAdaptiveBudget.Observe(humanLikeLoopWorkUs, humanLikeDueDepth);
        HumanLike::SchedulerBudget humanLikeBudget;
        humanLikeBudget.total = humanLikeAdaptiveBudget.CurrentBudget(humanLikeAmbientBudgetPerTick);
        humanLikeBudget.perPriority = { 0, 0, humanLikeBudget.total, 0, 0 };
        for (HumanLike::ScheduledWork const& job : humanLikeScheduler.TakeDue(humanLikeNowMs, humanLikeBudget))
            humanLikeScheduler.MarkReady(job);
    }

    humanLikeMetricsLogAgeMs += diff;
    if (humanLikeMetricsLogEnabled && humanLikeMetricsLogAgeMs >= humanLikeMetricsLogIntervalMs)
    {
        humanLikeMetricsLogAgeMs = 0;
        HumanLike::AdaptiveBudgetSnapshot const adaptive = humanLikeAdaptiveBudget.Snapshot();
        HumanLike::SchedulerMetrics const& metrics = humanLikeScheduler.Metrics();
        LOG_INFO("module.coa-playerbots",
            "HumanLike scheduler: enabled={}, bots={}, due={}, budget={}/{}, avgBotLoop={}us target={}us, "
            "scheduled={}, coalesced={}, dispatched={}, rejectedFull={}, throttled={}, recovered={}.",
            humanLikeEnabled, _botSessions.size(), humanLikeDueDepth, adaptive.currentBudget, adaptive.maxBudget,
            humanLikeLoopAverageUs, adaptive.targetWorkTimeUs, metrics.inserted, metrics.coalesced,
            metrics.dispatched, metrics.rejectedFull, adaptive.throttledSamples, adaptive.recoveredSamples);
    }

    // Active guild gather orders: check if bot collected the requested item, deposit into guild bank
    if (!_guildGatherOrders.empty())
    {
        for (auto itr = _guildGatherOrders.begin(); itr != _guildGatherOrders.end(); )
        {
            Player* bot = FindBotPlayer(itr->first.GetCounter());
            if (!bot || !bot->IsInWorld())
            {
                // Bot might be offline, loading, or mid-teleport -- NEVER erase the persistent order!
                ++itr;
                continue;
            }

            if (!bot->GetGuild())
            {
                DeleteGuildGatherOrder(itr->first);
                itr = _guildGatherOrders.erase(itr);
                continue;
            }

            uint32 itemEntry = itr->second.itemEntry;
            uint32 remaining = itr->second.remainingCount;
            uint32 held = bot->GetItemCount(itemEntry, false);
            if (held > 0)
            {
                uint32 toDeposit = std::min(held, remaining);
                uint32 deposited = GuildDepositItem(bot->GetGUID().GetCounter(), itemEntry, toDeposit, nullptr);
                if (deposited > 0)
                {
                    itr->second.gatheredCount += deposited;
                    if (deposited >= remaining)
                    {
                        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: guildgather order completed for bot '{}' (item {}).",
                            bot->GetName(), itemEntry);
                        DeleteGuildGatherOrder(itr->first);
                        itr = _guildGatherOrders.erase(itr);
                        continue;
                    }
                    else
                    {
                        itr->second.remainingCount -= deposited;
                        SaveGuildGatherOrder(itr->first, itr->second);
                    }
                }
            }
            ++itr;
        }
    }

    ProcessCraftOrders();

    _heartbeatTimer += diff;
    if (_heartbeatTimer < 10000)
        return;
    _heartbeatTimer = 0;

    // Auto-deposit excess gold (> 500g) into guild bank for active bots
    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot || !bot->IsInWorld() || !bot->GetGuild())
            continue;

        uint32 currentMoney = bot->GetMoney();
        constexpr uint32 goldLimit = 500 * GOLD;
        if (currentMoney > goldLimit)
        {
            uint32 excess = currentMoney - goldLimit;
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: bot '{}' auto-depositing excess gold ({} copper) to guild bank.",
                bot->GetName(), excess);
            GuildDepositMoney(bot->GetGUID().GetCounter(), excess, nullptr);
        }
    }

    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        LOG_DEBUG("module.coa-playerbots", "BotMgr heartbeat: account {} -> {}",
            session->GetAccountId(),
            bot ? (bot->IsInWorld() ? "in world" : "player exists, not in world") : "no player yet (login pending)");
    }

    CheckAllBotsMaxLevel();
}

void BotMgr::AdaptiveUpdate(uint32 diff)
{
    if (!sConfigMgr->GetOption<bool>("CoaBots.Adaptive.Enable", true))
        return;

    if (_adaptiveCooldownMs > diff)
    {
        _adaptiveCooldownMs -= diff;
        return;
    }
    _adaptiveCooldownMs = 0;

    uint32 const checkIntervalMs = sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.CheckIntervalMs", 60000);
    uint32 cooldownMs = sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.CooldownMs", 0);
    if (!cooldownMs)
        cooldownMs = checkIntervalMs;
    _adaptiveCheckTimer += diff;
    if (_adaptiveCheckTimer < checkIntervalMs)
        return;
    _adaptiveCheckTimer = 0;

    // Population is still moving (a login queue, a login in flight, seeding): let it settle, so a
    // startup burst cannot trigger a scale-down the moment the first companions arrive.
    if (!_pendingAutoLoginQueue.empty() || !_pendingBotLogins.empty() || BotSpawn::HasPendingRandomSpawns())
    {
        LOG_INFO("module.coa-playerbots",
            "BotMgr.Adaptive: settle gate held (auto-login queue {}, pending logins {}, pending random spawns {}); re-checking next cycle.",
            _pendingAutoLoginQueue.size(), _pendingBotLogins.size(), BotSpawn::HasPendingRandomSpawns());
        return;
    }

    uint32 const target = sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.TargetOnline", 50);
    if (!target)
        return;
    uint32 lowWatermark = sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.LowWatermark", 0);
    uint32 highWatermark = sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.HighWatermark", 0);
    if (!lowWatermark)
        lowWatermark = target * 8 / 10;
    if (!highWatermark)
        highWatermark = target * 12 / 10;
    lowWatermark = std::min(lowWatermark, target);
    highWatermark = std::max(highWatermark, target);

    uint32 online = 0;
    for (Player* bot : GetOnlineBots())
    {
        if (bot)
            ++online;
    }

    // Surface the effective window (auto-computed from TargetOnline when a watermark is 0) once,
    // so the numbers in the action lines below can be cross-checked against the config.
    if (_adaptiveLoggedLow != lowWatermark || _adaptiveLoggedHigh != highWatermark)
    {
        _adaptiveLoggedLow = lowWatermark;
        _adaptiveLoggedHigh = highWatermark;
        LOG_INFO("module.coa-playerbots",
            "BotMgr.Adaptive: population window target {} (low {}, high {}); {} companion(s) online now.",
            target, lowWatermark, highWatermark, online);
    }

    if (online <= lowWatermark)
    {
        uint32 const want = std::min(sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.MaxLoginsPerCycle", 10), target - online);
        if (!want)
            return;
        uint32 const queued = QueueAllBotsForAutoLogin(want);
        if (!queued)
        {
            LOG_INFO("module.coa-playerbots",
                "BotMgr.Adaptive: {} companion(s) online is under the low watermark ({}), but no offline registered companion is available to bring up (target {}).",
                online, lowWatermark, target);
            return;
        }
        _adaptiveCooldownMs = cooldownMs;
        LOG_INFO("module.coa-playerbots",
            "BotMgr.Adaptive: {} companion(s) online is under the low watermark ({}); queued {} for auto-login (target {}).",
            online, lowWatermark, queued, target);
        return;
    }

    if (online <= highWatermark)
        return; // inside the dead band -- the hysteresis that keeps a burst from flapping every cycle.

    uint32 const maxDrop = std::min(sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.MaxLogoutsPerCycle", 10), online - target);
    if (!maxDrop)
    {
        _adaptiveCooldownMs = cooldownMs;
        LOG_INFO("module.coa-playerbots", "BotMgr.Adaptive: scaled down 0 companion(s) to approach the target of {} (was {} online).",
            target, online);
        return;
    }
    time_t const now = time(nullptr);
    uint32 const minOnlineMs = sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.LogoutMinOnlineMs", 120000);
    struct Candidate
    {
        ObjectGuid::LowType guid;
        uint8 roleRank; // 0 = droppable DPS, 1 = support, 2 = tank/healer (kept longest)
        time_t since;
        std::string name;
    };
    std::vector<Candidate> candidates;
    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot || !bot->IsInWorld())
            continue;
        if (bot->GetGroup() || bot->InBattleground() || bot->IsInCombat() || bot->IsBeingTeleported())
            continue;
        if (sLFGMgr->GetState(bot->GetGUID()) != lfg::LFG_STATE_NONE)
            continue;
        auto const sinceIt = _botOnlineSince.find(bot->GetGUID().GetCounter());
        time_t const since = sinceIt == _botOnlineSince.end() ? now : sinceIt->second;
        if (minOnlineMs && uint64(now - since) * 1000 < minOnlineMs)
            continue;

        uint8 roleRank = 0;
        switch (BotAI::GetRole(bot->GetGUID()))
        {
            case BotRole::Tank:
            case BotRole::Healer: roleRank = 2; break;
            case BotRole::Support: roleRank = 1; break;
            default: break;
        }
        candidates.push_back({bot->GetGUID().GetCounter(), roleRank, since, bot->GetName()});
    }

    if (candidates.empty())
    {
        LOG_INFO("module.coa-playerbots",
            "BotMgr.Adaptive: {} companion(s) online exceeds the high watermark ({}), but none is idle enough to scale down (target {}).",
            online, highWatermark, target);
        return;
    }

    // Coverage-preserving order: drop DPS before support before tank/healer, and the most recently
    // logged-in first, so longer-lived companions (and their zone progress) survive.
    std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b)
    {
        if (a.roleRank != b.roleRank)
            return a.roleRank < b.roleRank;
        return a.since > b.since;
    });

    uint32 dropped = 0;
    for (Candidate const& candidate : candidates)
    {
        if (dropped >= maxDrop)
            break;
        if (IsProtectedBot(candidate.guid))
            continue;
        LOG_INFO("module.coa-playerbots",
            "BotMgr.Adaptive: scaling down '{}' -- {} companion(s) online is above the high watermark ({}), target {}.",
            candidate.name, online, highWatermark, target);
        DespawnBot(candidate.guid, nullptr);
        ++dropped;
    }
    if (!dropped)
    {
        LOG_INFO("module.coa-playerbots",
            "BotMgr.Adaptive: {} companion(s) online exceeds the high watermark ({}), but none is idle enough to scale down (target {}).",
            online, highWatermark, target);
        return;
    }
    _adaptiveCooldownMs = cooldownMs;
    LOG_INFO("module.coa-playerbots", "BotMgr.Adaptive: scaled down {} companion(s) to approach the target of {} (was {} online).",
        dropped, target, online);
}

void BotMgr::CheckAllBotsMaxLevel()
{
    uint8 maxLevel = uint8(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL));

    bool anyBot = false;
    bool allMax = true;
    for (WorldSession* session : _botSessions)
    {
        Player* bot = session->GetPlayer();
        if (!bot || !bot->IsInWorld())
            continue;
        anyBot = true;
        if (bot->GetLevel() < maxLevel)
        {
            allMax = false;
            break;
        }
    }

    if (!anyBot || !allMax)
    {
        _allBotsMaxLevelNotified = false; // re-arm: a fresh notice is warranted next time this becomes true
        return;
    }

    if (_allBotsMaxLevelNotified)
        return;
    _allBotsMaxLevelNotified = true;

    LOG_INFO("module.coa-playerbots",
        "BotMgr: every active bot companion is already level {} -- no lower-level one left in the "
        "active roster to keep leveling. Spawning a fresh 'twink' isn't automated (no config-listed "
        "twink pool exists yet, and this project never creates characters without being asked) -- "
        "spawn an existing lower-level character yourself with `.botcmd spawnbot <guid>` if you want "
        "someone leveling in the world again.", uint32(maxLevel));
}

namespace
{
class coa_bot_restore_group_script : public PlayerScript
{
public:
    coa_bot_restore_group_script() : PlayerScript("coa_bot_restore_group_script", { PLAYERHOOK_ON_LOGIN }) { }

    void OnPlayerLogin(Player* player) override
    {
        sBotMgr->RestoreGroupBotsOnLogin(player);
    }
};
}

void AddSC_coa_bot_restore_group_script()
{
    new coa_bot_restore_group_script();
}

namespace
{
// Confirmed live: a real player leaving/being removed from a group that still has bots in it
// left the bots grouped together with a BOT promoted to leader (Group's normal
// leader-succession picks the next member regardless of bot/real status) -- they kept following
// whatever stale leader-position state they had instead of resuming their own idle/solo
// behavior, since nothing ever told them the group no longer has a real commander. Only acts
// when the departing member is real AND no real player is left afterward -- a group with two
// real players where one leaves should leave the bots alone, and a bot leaving/getting kicked/
// despawned on its own shouldn't cascade into disbanding everyone else's group.
class coa_bot_leaderless_group_script : public GroupScript
{
public:
    coa_bot_leaderless_group_script() : GroupScript("coa_bot_leaderless_group_script", { GROUPHOOK_CAN_GROUP_CREATE, GROUPHOOK_CAN_GROUP_ADD_MEMBER, GROUPHOOK_ON_REMOVE_MEMBER, GROUPHOOK_ON_DISBAND }) { }

    static bool IsBotCharacter(ObjectGuid guid)
    {
        return BotMgr::IsBotAccountId(sCharacterCache->GetCharacterAccountIdByGuid(guid));
    }

    static bool IsBotSessionPlayer(Player const* player)
    {
        return player && player->GetSession() && BotMgr::IsBotAccountId(player->GetSession()->GetAccountId());
    }

    static bool HasRealMember(Group const* group)
    {
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            if (!IsBotCharacter(slot.guid))
                return true;
        return false;
    }

    // Hard rule: a party made of companions only may neither be created nor grown. A real player
    // may still invite companions into their own party (the leader is real and already a member
    // by the time companions are added), and LFG/quick-fill can still add them to a real player's
    // group. Battleground/battlefield raids are the battle's own bookkeeping, not a player party.
    bool CanGroupCreate(Group* group, Player* leader) override
    {
        if (!group || !leader)
            return false;
        if (group->isBGGroup() || group->isBFGroup())
            return true;
        if (!IsBotSessionPlayer(leader))
            return true;

        LOG_DEBUG("module.coa-playerbots", "GroupGuard: refused group creation led by companion '{}' -- a party cannot contain only companions.",
                  leader->GetName());
        return false;
    }

    bool CanGroupAddMember(Group* group, Player* member) override
    {
        if (!group || !member)
            return false;
        if (group->isBGGroup() || group->isBFGroup())
            return true;
        if (!IsBotSessionPlayer(member))
            return true;
        if (HasRealMember(group))
            return true;

        LOG_DEBUG("module.coa-playerbots", "GroupGuard: refused to add companion '{}' to group {} -- it has no real player.",
                  member->GetName(), group->GetGUID().GetCounter());
        return false;
    }

    // A disbanded group's shared combat snapshot (interrupt assignments) would otherwise wait for the idle sweep.
    void OnDisband(Group* group) override
    {
        if (!group)
            return;

        BotAI::GroupDirector::ForgetGroup(group->GetGUID());

        // A battleground/battlefield raid is the battle's own bookkeeping, not a player's party:
        // its companions are recycled by the pool script in BotBattlegroundFill.cpp when the
        // battle removes them, so recycling them from here would fight the engine's leave path.
        if (group->isBGGroup() || group->isBFGroup())
            return;

        // A disbanded party leaves its bots with nothing to do: hand each one back to the available
        // pool, so the next group that asks for a companion gets a bot standing in the world again.
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            if (IsBotCharacter(slot.guid))
                sBotMgr->QueueBotGroupLeave(slot.guid);
    }

    void OnRemoveMember(Group* group, ObjectGuid guid, RemoveMethod /*method*/, ObjectGuid /*kicker*/, char const* /*reason*/) override
    {
        if (!sBotMgr->BotsEnabled() || !group)
            return;

        // Same kill-switch as BotMgr::ReleaseBotToPool, checked at the enqueue side too so no
        // pending entry is built up while it is off.
        if (!sConfigMgr->GetOption<bool>("CoaBots.Pool.ReleaseOnPartyEnd", true))
            return;

        // An LFG group is mid-transition here (forming, role-checking, loading into or out of a
        // dungeon); its members are removed and re-added by LFG itself. Releasing the companions
        // during that window is what turned one queue into a release/teleport/group-update loop.
        if (group->isLFGGroup() || sLFGMgr->GetState(group->GetGUID()) != lfg::LFG_STATE_NONE)
            return;
        // Same reasoning for battleground/battlefield raids: the battle tears them down itself, and
        // BotBattlegroundFill's pool script (not a player's leave) is what frees their companions.
        if (group->isBGGroup() || group->isBFGroup())
            return;
        if (IsBotCharacter(guid))
            return; // a bot leaving on its own isn't a reason for the rest to bail too

        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            if (!IsBotCharacter(slot.guid))
                return; // another real player is still here -- bots still have someone to follow

        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            sBotMgr->QueueBotGroupLeave(slot.guid);
    }
};
}

void AddSC_coa_bot_leaderless_group_script()
{
    new coa_bot_leaderless_group_script();
}

// ---------------------------------------------------------------------------------------------
// On-demand ("lazy") population. When CoaBots.Adaptive.TargetOnline is 0 and CoaBots.Lazy.Enable
// is on, no companion is raised at startup: a batch is only pulled once a real player has waited
// CoaBots.Lazy.BgWaitSeconds in a battleground queue, and companions that nobody is using are
// recycled after CoaBots.Lazy.IdleSeconds. LFG waits use BotLfgFill's own scheduler, which reads
// CoaBots.Lazy.LfgWaitSeconds instead of CoaBots.LfgFill.PlayerQueue.WaitMs in this mode.
// ---------------------------------------------------------------------------------------------

bool BotMgr::LazyOnDemandMode()
{
    return sConfigMgr->GetOption<bool>("CoaBots.Lazy.Enable", true) &&
        sConfigMgr->GetOption<uint32>("CoaBots.Adaptive.TargetOnline", 0) == 0;
}

void BotMgr::NotifyLazyWait(Player* player, char const* reason)
{
    if (!player || !player->GetSession() || player->GetSession()->IsBot())
        return;
    if (!sConfigMgr->GetOption<bool>("CoaBots.Lazy.NotifyPlayerOnWait", true))
        return;

    std::string const text = sConfigMgr->GetOption<std::string>("CoaBots.Lazy.NotifyText", "正在为你调配队友，约 3 分钟。");
    if (text.empty())
        return;

    player->SendSystemMessage(text);
    LOG_INFO("module.coa-playerbots.lazy", "BotLazy: told player '{}' we are raising companions ({}).", player->GetName(), reason);
}

void BotMgr::RecordLazyBattlegroundJoin(Player* player, uint32 bgQueueTypeId, uint32 bgTypeId, uint32 bracketId)
{
    if (!player || !LazyOnDemandMode())
        return;

    ObjectGuid::LowType const low = player->GetGUID().GetCounter();
    for (LazyBattlegroundWait const& watch : _lazyBgWatchers)
        if (watch.guid == low && watch.bgQueueTypeId == bgQueueTypeId)
            return; // already watching this player in this queue

    _lazyBgWatchers.push_back({ low, bgQueueTypeId, bgTypeId, bracketId, 0, false });
    LOG_INFO("module.coa-playerbots.lazy",
        "BotLazy: player '{}' queued for battleground type {} (queue {}, bracket {}); companions raised after {}s if still waiting.",
        player->GetName(), bgTypeId, bgQueueTypeId, bracketId, sConfigMgr->GetOption<uint32>("CoaBots.Lazy.BgWaitSeconds", 60));
}

void BotMgr::LazyUpdate(uint32 diff)
{
    if (!LazyOnDemandMode())
    {
        if (!_lazyBgWatchers.empty() || _lazyWait.Size())
        {
            _lazyBgWatchers.clear();
            _lazyWait.ClearAll();
            _lazyGate.Clear();
        }
        return;
    }

    // One poll per second is enough: thresholds are seconds-scale and this keeps the sweep cheap
    // with a full population online.
    _lazyTickTimer += diff;
    constexpr uint32 POLL_MS = 1000;
    if (_lazyTickTimer < POLL_MS)
        return;
    uint32 const elapsed = _lazyTickTimer;
    _lazyTickTimer = 0;

    uint32 const bgWaitMs = sConfigMgr->GetOption<uint32>("CoaBots.Lazy.BgWaitSeconds", 60) * 1000;
    uint32 const retryMs = sConfigMgr->GetOption<uint32>("CoaBots.Lazy.RetrySeconds", 30) * 1000;
    uint32 const idleMs = sConfigMgr->GetOption<uint32>("CoaBots.Lazy.IdleSeconds", 600) * 1000;
    uint32 const hardCap = sConfigMgr->GetOption<uint32>("CoaBots.Lazy.MaxOnlineHardCap", 100);

    std::vector<Player*> online = GetOnlineBots();
    online.erase(std::remove(online.begin(), online.end(), nullptr), online.end());
    bool const atHardCap = hardCap != 0 && online.size() >= hardCap;

    // 1. Battleground: after BgWaitSeconds of real waiting, raise companions for that exact
    //    bracket. The fill reuses idle online bots first and creates new ones only when the pool
    //    is empty; the hard cap is checked before every pull.
    for (auto it = _lazyBgWatchers.begin(); it != _lazyBgWatchers.end();)
    {
        ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(it->guid);
        Player* player = ObjectAccessor::FindConnectedPlayer(guid);
        if (!player || !player->InBattlegroundQueueForBattlegroundQueueType((BattlegroundQueueTypeId)it->bgQueueTypeId))
        {
            it = _lazyBgWatchers.erase(it);
            continue;
        }

        it->waitedMs += elapsed;
        if (it->waitedMs >= bgWaitMs && it->waitedMs >= it->nextRetryMs)
        {
            uint32 const perDemand = sConfigMgr->GetOption<uint32>("CoaBots.Lazy.MaxBotsPerDemand", 25);
            uint32 const pull = BotLazy::PullCount(perDemand, (uint32)online.size(), perDemand, hardCap);
            if (pull == 0)
            {
                LOG_INFO("module.coa-playerbots.lazy",
                    "BotLazy: player '{}' waited {}s for battleground type {}, but the companion hard cap is reached ({} online, cap {}); retrying in {}s.",
                    player->GetName(), it->waitedMs / 1000, it->bgTypeId, online.size(), hardCap, retryMs / 1000);
            }
            else
            {
                LOG_INFO("module.coa-playerbots.lazy",
                    "BotLazy: player '{}' waited {}s for battleground type {} (bracket {}); raising companions for the queue now ({} online, cap {}).",
                    player->GetName(), it->waitedMs / 1000, it->bgTypeId, it->bracketId, online.size(), hardCap);
                BotBGFill::FillBattlegroundQueueForBracket((BattlegroundQueueTypeId)it->bgQueueTypeId,
                    (BattlegroundTypeId)it->bgTypeId, (BattlegroundBracketId)it->bracketId, pull);
                online = GetOnlineBots();
                online.erase(std::remove(online.begin(), online.end(), nullptr), online.end());
            }
            // The player is still queued: keep watching and allow the next attempt only after the
            // retry interval. This is the "pool was busy/empty" boundary: the wait does not end,
            // it degrades to a bounded retry loop instead of a single missed pull.
            it->nextRetryMs = it->waitedMs + retryMs;
        }

        ++it;
    }

    // 2. Recycle companions nobody is using: no group, not fighting, not in an instance or a
    //    battleground, and past IdleSeconds of online time. DespawnBot is the normal logout path
    //    (saves the character, keeps the account registered, so the next demand can raise it again).
    time_t const now = time(nullptr);
    for (Player* bot : online)
    {
        if (!bot || IsProtectedBot(bot) || bot->IsInCombat() || bot->GetGroup())
            continue;
        if (bot->InBattleground() || (bot->GetMap() && bot->GetMap()->IsDungeon()))
            continue;

        auto const sinceIt = _botOnlineSince.find(bot->GetGUID().GetCounter());
        if (sinceIt == _botOnlineSince.end() || now < sinceIt->second)
            continue;
        if ((uint64)(now - sinceIt->second) * 1000 < idleMs)
            continue;

        LOG_INFO("module.coa-playerbots.lazy",
            "BotLazy: recycling idle companion '{}' (guid {}) after {}s online.",
            bot->GetName(), bot->GetGUID().GetCounter(), uint32(now - sinceIt->second));
        DespawnBot(bot->GetGUID().GetCounter(), nullptr);
    }
}
