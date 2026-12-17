#include "BotGear.h"
#include "BotStrings.h"
#include "AscensionClassServiceBridge.h"
#include "BotPerformance.h"
#include "BotGearPolicy.h"
#include "BotAI.h"
#include "BotMgr.h"
#include "BotSpawnRandom.h"
#include "Chat.h"
#include "ClientDBC.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Mail.h"
#include "Player.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "WorldSession.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <set>
#include <fstream>
#include <map>
#include <unordered_set>
#include <unordered_map>
#include <vector>

namespace BotGear
{
namespace
{
std::unordered_set<uint32> excluded;
std::unordered_set<uint32> missingEquipmentDisplays;
bool catalogueReady = false;
bool catalogueLoaded = false;
bool queueLoaded = false;
std::deque<uint32> pending;
std::unordered_set<uint64> archivedEntries;
uint32 throttle = 0;
// Level-cap group band per bot (see BotGear::SetItemLevelBand): the outfit a group pass produced has
// to stay acceptable for every later repair/refit pass, so the band outlives the pass that set it.
// Only the next group replaces it; leaving a group deliberately changes nothing.
std::unordered_map<uint64, BotGearPolicy::ItemLevelBand> groupBands;

bool LoadCatalogue()
{
    if (catalogueLoaded)
        return catalogueReady;
    catalogueLoaded = true;
    std::ifstream modelCatalogue(GetClientDBCPath("coa_missing_equipment_displays.txt"));
    if (modelCatalogue)
    {
        uint32 display = 0;
        while (modelCatalogue >> display)
            missingEquipmentDisplays.insert(display);
        LOG_INFO("module.coa-playerbots", "Bot gear: excluded {} missing equipment displays.",
            missingEquipmentDisplays.size());
    }
    else
        LOG_WARN("module.coa-playerbots", "Bot gear: client equipment model audit unavailable.");
    ClientDBC vanity;
    if (!vanity.Load(GetClientDBCPath("VanityCollection.dbc"), 77))
    {
        LOG_ERROR("module.coa-playerbots", "Bot gear: vanity catalogue unavailable; automatic equipment disabled.");
        return false;
    }
    for (uint32 row = 0; row < vanity.GetRecordCount(); ++row)
        excluded.insert(vanity.GetRecord(row).GetUInt32(1));
    auto add = [](QueryResult result)
    {
        if (result)
            do { excluded.insert(result->Fetch()[0].Get<uint32>()); } while (result->NextRow());
    };
    add(WorldDatabase.Query("SELECT item FROM game_event_npc_vendor"));
    add(WorldDatabase.Query("SELECT l.Item FROM creature_loot_template l JOIN creature_template t "
        "ON t.lootid=l.Entry JOIN creature c ON c.id=t.entry JOIN game_event_creature e ON e.guid=c.guid"));
    add(WorldDatabase.Query("SELECT l.Item FROM gameobject_loot_template l JOIN gameobject_template t "
        "ON t.Data1=l.Entry JOIN gameobject g ON g.id=t.entry JOIN game_event_gameobject e ON e.guid=g.guid "
        "WHERE t.type IN (3,25)"));
    std::deque<uint32> references;
    if (QueryResult result = WorldDatabase.Query(
        "SELECT l.Reference FROM creature_loot_template l JOIN creature_template t ON t.lootid=l.Entry "
        "JOIN creature c ON c.id=t.entry JOIN game_event_creature e ON e.guid=c.guid WHERE l.Reference>0 "
        "UNION SELECT l.Reference FROM gameobject_loot_template l JOIN gameobject_template t ON t.Data1=l.Entry "
        "JOIN gameobject g ON g.id=t.entry JOIN game_event_gameobject e ON e.guid=g.guid "
        "WHERE t.type IN (3,25) AND l.Reference>0"))
        do { references.push_back(result->Fetch()[0].Get<uint32>()); } while (result->NextRow());
    std::unordered_map<uint32, std::vector<std::pair<uint32, uint32>>> loot;
    if (QueryResult result = WorldDatabase.Query("SELECT Entry,Item,Reference FROM reference_loot_template"))
        do
        {
            Field* f = result->Fetch();
            loot[f[0].Get<uint32>()].emplace_back(f[1].Get<uint32>(), f[2].Get<uint32>());
        } while (result->NextRow());
    std::unordered_set<uint32> visited;
    while (!references.empty())
    {
        uint32 reference = references.front();
        references.pop_front();
        if (!visited.insert(reference).second)
            continue;
        for (auto const& [item, next] : loot[reference])
        {
            if (item)
                excluded.insert(item);
            if (next)
                references.push_back(next);
        }
    }
    if (QueryResult result = WorldDatabase.Query(
        "SELECT q.RewardItem1,q.RewardItem2,q.RewardItem3,q.RewardItem4,"
        "q.RewardChoiceItemID1,q.RewardChoiceItemID2,q.RewardChoiceItemID3,"
        "q.RewardChoiceItemID4,q.RewardChoiceItemID5,q.RewardChoiceItemID6 FROM quest_template q "
        "JOIN (SELECT questId AS quest FROM game_event_seasonal_questrelation UNION "
        "SELECT quest FROM game_event_creature_quest UNION SELECT quest FROM game_event_gameobject_quest) e ON e.quest=q.ID"))
        do
        {
            for (unsigned column = 0; column < 10; ++column)
                excluded.insert(result->Fetch()[column].Get<uint32>());
        } while (result->NextRow());
    catalogueReady = true;
    return true;
}

void LoadQueue()
{
    if (queueLoaded)
        return;
    queueLoaded = true;
    CharacterDatabase.DirectExecute("CREATE TABLE IF NOT EXISTS coa_bot_gear_queue "
        "(guid INT UNSIGNED NOT NULL PRIMARY KEY)");
    CharacterDatabase.DirectExecute("CREATE TABLE IF NOT EXISTS coa_bot_gear_history "
        "(guid INT UNSIGNED NOT NULL, slot TINYINT UNSIGNED NOT NULL, item_guid INT UNSIGNED NOT NULL, "
        "entry INT UNSIGNED NOT NULL, replaced_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP, "
        "PRIMARY KEY (guid,slot,item_guid))");
    if (QueryResult result = CharacterDatabase.Query("SELECT guid,entry FROM coa_bot_gear_history"))
        do
        {
            Field* f = result->Fetch();
            archivedEntries.insert((uint64(f[0].Get<uint32>()) << 32) | f[1].Get<uint32>());
        } while (result->NextRow());
    if (QueryResult result = CharacterDatabase.Query("SELECT guid FROM coa_bot_gear_queue ORDER BY guid"))
        do { pending.push_back(result->Fetch()[0].Get<uint32>()); } while (result->NextRow());
}

unsigned ItemPower(ItemTemplate const* item, bool pvp)
{
    unsigned power = 0;
    for (auto const& spell : item->Spells)
        if (spell.SpellTrigger == ITEM_SPELLTRIGGER_ON_EQUIP)
            power += pvp ? BotGearPolicy::PvpPower(spell.SpellId) : BotGearPolicy::PvePower(spell.SpellId);
    return power;
}
}

bool Ready()
{
    return LoadCatalogue();
}

namespace
{
// The band a grouped level-cap bot wears, or nullptr when it never joined a group (then the fixed
// tier-one band decides, as before).
BotGearPolicy::ItemLevelBand const* GroupBand(Player* bot)
{
    if (!bot)
        return nullptr;
    auto found = groupBands.find(bot->GetGUID().GetCounter());
    return found == groupBands.end() ? nullptr : &found->second;
}

// Why the levelling-era gate refuses an item (nullptr when it accepts). `band` only applies at the
// level cap: it is the group band when the bot wears one, and nullptr means the fixed tier-one band.
char const* RejectDetail(uint8 level, ItemTemplate const* item, BotGearPolicy::ItemLevelBand const* band = nullptr)
{
    if (!item)
        return "no-item";
    if (level >= BotGearPolicy::HeirloomLevelCap && band)
    {
        // A group band replaces the fixed item-level ceiling with the adjusted level it asks for: the
        // realm's level-60 pool reaches raw item levels far above MaxItemLevel(60) and epics keep their
        // raw item level (see BotGearPolicy::GroupGearMaxItemLevel). Usability and the level window
        // still hold; only the item-level window moves.
        if (item->RequiredLevel > level || item->Quality > BotGearPolicy::MaxQuality(level))
            return "fits-level";
    }
    else if (!BotGearPolicy::FitsLevel(level, item->RequiredLevel, item->ItemLevel, item->Quality))
        return "fits-level";
    if (item->HolidayId || item->Map || item->Area || BotAI::IsProfessionTool(item))
        return "event-or-tool";
    if (!LoadCatalogue())
        return "catalogue";
    // The exclusion list is a levelling-era guard (event vendors, event loot, vanity sets); the T1 band
    // at the cap is a closed set of its own, and those pieces are sold by the realm's own vendors.
    if (level < BotGearPolicy::HeirloomLevelCap && excluded.count(item->ItemId))
        return "excluded";
    if ((item->InventoryType == INVTYPE_HEAD || item->InventoryType == INVTYPE_SHOULDERS) &&
        (!item->DisplayInfoID || missingEquipmentDisplays.count(item->DisplayInfoID)))
        return "display";
    if (level >= BotGearPolicy::HeirloomLevelCap && band)
    {
        // The group band is an upgrade target, never a floor. A band derived from the leader's average
        // can sit above every candidate the realm's pool has for this bot; refusing the fixed tier-one
        // epics in that case left it with no candidate at all and an empty outfit. The tier-one band is
        // therefore always acceptable too (see BotGearPolicy::CapAccepts).
        if (!BotGearPolicy::CapAccepts(
                item->GetItemLevelIncludingQuality(level), item->ItemLevel, item->Quality, band))
            return "group-band";
    }
    else if (level >= BotGearPolicy::HeirloomLevelCap &&
        !BotGearPolicy::IsTierOnePiece(item->ItemLevel, item->Quality))
        return "tier-one-band";
    // Same reasoning for the power ceiling: it keeps levelling gear from out-scaling the bot, while a
    // tier-one piece is defined by the band and may legitimately carry a full set of power spells.
    unsigned powerCap = level < 60 ? 0 : level < 80 ? 15 : 25;
    if (level < BotGearPolicy::HeirloomLevelCap && (ItemPower(item, true) > powerCap || ItemPower(item, false) > powerCap))
        return "power-cap";
    std::string name = item->Name1;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
    for (char const* marker : { "rpgitem", "[ph]", " ph ", "test", "monster - ", "deprecated", "[dnd]", "npc " })
        if (name.find(marker) != std::string::npos)
            return "name-marker";
    return nullptr;
}

} // namespace

bool AllowedAtLevel(uint8 level, ItemTemplate const* item)
{
    return !RejectDetail(level, item);
}

bool IsHeirloomOnlyLevel(uint8 level)
{
    return level && level < BotGearPolicy::HeirloomLevelCap;
}

void SetItemLevelBand(Player* bot, uint32 low, uint32 high)
{
    if (!bot)
        return;
    uint32 const ceiling = BotGearPolicy::GroupGearMaxItemLevel;
    uint32 const lower = std::min<uint32>(low ? low : 1u, ceiling);
    uint32 const upper = std::max<uint32>(lower, std::min<uint32>(high ? high : ceiling, ceiling));
    groupBands[bot->GetGUID().GetCounter()] = BotGearPolicy::ItemLevelBand{ lower, upper };
    LOG_DEBUG("module.coa-playerbots.gear", "'{}' group gear band set to adjusted item level {}-{}.",
        bot->GetName(), lower, upper);
}

void ClearItemLevelBand(Player* bot)
{
    if (bot)
        groupBands.erase(bot->GetGUID().GetCounter());
}

bool HasItemLevelBand(Player* bot)
{
    return GroupBand(bot) != nullptr;
}

// Heirloom gate: the quality bit is the authority (name matching is never used anywhere in the gear
// path), plus what the class can actually equip. Deliberately no item-level ceiling (an heirloom's
// item level is computed from the owner's level), no per-level power cap (heirlooms carry no Ascension
// power spells) and no catalogue exclusion (heirloom vendors sit in the excluded event lists).
bool AllowedHeirloom(Player* bot, ItemTemplate const* item)
{
    if (!bot || !item || !BotGearPolicy::IsHeirloomQuality(item->Quality))
        return false;
    if (item->Class != ITEM_CLASS_WEAPON && item->Class != ITEM_CLASS_ARMOR)
        return false;
    if (!BotGearPolicy::HeirloomFitsLevel(bot->GetLevel(), item->RequiredLevel) ||
        item->HolidayId || item->Map || item->Area || BotAI::IsProfessionTool(item))
        return false;
    // Only the missing-display set comes from the catalogue; heirlooms do not depend on the rest of it.
    LoadCatalogue();
    if ((item->InventoryType == INVTYPE_HEAD || item->InventoryType == INVTYPE_SHOULDERS) &&
        (!item->DisplayInfoID || missingEquipmentDisplays.count(item->DisplayInfoID)))
        return false;
    return bot->CanUseItem(item) == EQUIP_ERR_OK;
}

void EnsureProficiency(Player* bot, ItemTemplate const* item)
{
    if (!bot || !item)
        return;

    uint32 const skill = item->GetSkill();
    if (!skill || bot->HasSkill(skill))
        return;

    // The class gate still decides: SynchronizeProficiencies strips a proficiency the class may not
    // hold, so granting one here would only be removed again by the next synchronisation.
    if (!AscensionClassServiceBridge::IsProficiencySkillAllowed(bot, uint16(skill)))
        return;

    // Bot sessions are cloned character rows: they never run character creation, and the test realm's
    // playercreateinfo_skills has no row for a custom CoA class, so the race/class default skill rows are
    // absent. Without them Player::CanUseItem(Item*) refuses armour and weapons that both the item
    // template and the class tier already allow. Grant exactly the proficiency of the item being worn,
    // like a GM handing over gear, instead of declaring the whole proficiency check optional.
    bot->SetSkill(skill, 1, 1, 1);

    LOG_DEBUG("module.coa-playerbots.gear", "'{}' gained proficiency {} for entry {}.",
        bot->GetName(), skill, item->ItemId);
}

bool ArmorProficiencyAllowed(Player* bot, ItemTemplate const* item)
{
    if (!bot || !item || item->Class != ITEM_CLASS_ARMOR)
        return true;

    uint32 const skill = item->GetSkill();
    return skill == 0 || AscensionClassServiceBridge::IsProficiencySkillAllowed(bot, uint16(skill));
}

namespace
{
std::vector<uint32> heirloomEntries;
bool heirloomEntriesLoaded = false;

void LoadHeirloomEntries()
{
    if (heirloomEntriesLoaded)
        return;
    heirloomEntriesLoaded = true;
    if (QueryResult result = WorldDatabase.Query("SELECT entry FROM item_template WHERE Quality = 7"))
        do { heirloomEntries.push_back(result->Fetch()[0].Get<uint32>()); } while (result->NextRow());
    LOG_INFO("module.coa-playerbots", "Bot gear: {} heirloom templates available for the levelling fallback.",
        heirloomEntries.size());
}

// Heirlooms this bot can actually wear, cached per bot and level: what matters is which inventory
// types the picker has a piece for, so a slot no heirloom covers can fall back to normal gear.
struct BotHeirloomSupply
{
    uint8 level = 0;
    std::vector<std::pair<uint32, uint32>> items; // (inventory type, entry)
};
std::unordered_map<uint64, BotHeirloomSupply> heirloomSupply;

BotHeirloomSupply const& SupplyFor(Player* bot)
{
    BotHeirloomSupply& supply = heirloomSupply[bot->GetGUID().GetCounter()];
    if (supply.level == bot->GetLevel())
        return supply;
    LoadHeirloomEntries();
    supply.items.clear();
    supply.level = bot->GetLevel();
    for (uint32 entry : heirloomEntries)
        if (ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry))
            if (proto->InventoryType && AllowedHeirloom(bot, proto))
                supply.items.emplace_back(uint32(proto->InventoryType), entry);
    return supply;
}

uint32 SlotInventoryType(uint32 inventoryType)
{
    // Robes occupy the chest slot (INVTYPE_ROBE is a chest piece cut from cloth).
    return inventoryType == INVTYPE_ROBE ? uint32(INVTYPE_CHEST) : inventoryType;
}

// Does the heirloom supply still leave this inventory type for normal gear? Each heirloom is
// unique-equipped, so the supply covers one slot per distinct item: the second ring or trinket slot
// of a bot with a single heirloom ring is a normal-gear slot on purpose (the picker splits the pair
// and would otherwise leave it empty).
bool HeirloomCoversInventoryType(Player* bot, uint32 inventoryType)
{
    uint32 const wanted = SlotInventoryType(inventoryType);
    std::vector<uint32> available;
    for (auto const& [type, entry] : SupplyFor(bot).items)
        if (SlotInventoryType(type) == wanted && std::find(available.begin(), available.end(), entry) == available.end())
            available.push_back(entry);
    if (available.empty())
        return false;
    size_t worn = 0;
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        Item* wornItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!wornItem || !BotGearPolicy::IsHeirloomQuality(wornItem->GetTemplate()->Quality) ||
            SlotInventoryType(wornItem->GetTemplate()->InventoryType) != wanted)
            continue;
        if (std::find(available.begin(), available.end(), wornItem->GetEntry()) != available.end())
            ++worn;
    }
    return worn < available.size();
}

// The normal-item gate: level/quality/item-level rules (with the group band at the cap), the armour
// proficiency the class tier allows, and what the engine says the bot can actually equip.
bool AllowedNormalPiece(Player* bot, ItemTemplate const* item, BotGearPolicy::ItemLevelBand const* band)
{
    if (!item)
        return false;
    if (RejectDetail(bot->GetLevel(), item, band))
        return false;
    if (!ArmorProficiencyAllowed(bot, item))
        return false;
    if (bot->CanUseItem(item) != EQUIP_ERR_OK)
        return false;
    bool pvp = bot->InBattleground() || bot->InArena() || bot->GetPlayerSetting("coa.bot.gear", 0).value == 1;
    return BotGearPolicy::PowerGateAccepts(pvp, ItemPower(item, false), ItemPower(item, true));
}
} // namespace

namespace
{
// The AllowedNormalPiece gate, naming the category that refused the piece (nullptr when accepted).
char const* RejectNormalPieceDetail(Player* bot, ItemTemplate const* item, BotGearPolicy::ItemLevelBand const* band)
{
    if (char const* detail = RejectDetail(bot->GetLevel(), item, band))
        return detail;
    if (!ArmorProficiencyAllowed(bot, item))
        return "armor-proficiency";
    if (bot->CanUseItem(item) != EQUIP_ERR_OK)
        return "can-use";
    bool pvp = bot->InBattleground() || bot->InArena() || bot->GetPlayerSetting("coa.bot.gear", 0).value == 1;
    if (!BotGearPolicy::PowerGateAccepts(pvp, ItemPower(item, false), ItemPower(item, true)))
        return "power-gate";
    return nullptr;
}

// Counters behind NoteEmptyPool. The world thread is the only writer (GearPool runs from the gear
// passes), so plain containers are enough.
std::map<std::string, uint64> emptyPoolRejects;
uint64 emptyPoolCalls = 0;
std::chrono::steady_clock::time_point emptyPoolLastLog{};
} // namespace

bool Allowed(Player* bot, ItemTemplate const* item)
{
    return RejectReason(bot, item) == nullptr;
}

char const* RejectReason(Player* bot, ItemTemplate const* item)
{
    if (!bot || !item)
        return "no-item";
    if (IsHeirloomOnlyLevel(bot->GetLevel()))
    {
        // Heirlooms are the first choice below the cap, not the only legal one. A slot no heirloom
        // covers -- a kit whose weapon subclass has none, a class with no ranged heirloom, the second
        // ring or trinket slot behind a single one -- used to stay empty for the whole levelling road
        // because this gate refused every green outright. A level-appropriate normal piece is legal
        // exactly there (HeirloomCoversInventoryType tells the two cases apart), and a levelling bot
        // never trades an heirloom it already wears for one: the fallback pass only fills empty slots.
        if (AllowedHeirloom(bot, item))
            return nullptr;
        if (HeirloomCoversInventoryType(bot, item->InventoryType))
            return "heirloom-slot";
        return RejectNormalPieceDetail(bot, item, nullptr);
    }
    // A grouped companion keeps the band its group pass chose, and the fixed tier-one band stays a
    // floor under it: the band outlives the pass that set it, so a band the pool cannot fill must not
    // leave the bot with nothing to wear (BotGearPolicy::CapAccepts).
    return RejectNormalPieceDetail(bot, item, GroupBand(bot));
}

void NoteEmptyPool(Player* bot, uint32 itemClass, uint32 subclass, uint32 inventoryType, uint8 level,
    std::map<std::string, uint64> const& rejects)
{
    for (auto const& entry : rejects)
        emptyPoolRejects[entry.first] += entry.second;
    ++emptyPoolCalls;
    auto const now = std::chrono::steady_clock::now();
    if (emptyPoolLastLog.time_since_epoch().count() != 0 &&
        now - emptyPoolLastLog < std::chrono::seconds(60))
        return;
    emptyPoolLastLog = now;
    std::vector<std::pair<uint64, std::string>> ranked;
    ranked.reserve(emptyPoolRejects.size());
    for (auto const& entry : emptyPoolRejects)
        ranked.emplace_back(entry.second, entry.first);
    std::sort(ranked.begin(), ranked.end(), [](auto const& a, auto const& b)
    {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    std::string summary;
    for (size_t i = 0; i < ranked.size() && i < 8; ++i)
    {
        if (!summary.empty())
            summary += ", ";
        summary += ranked[i].second + "=" + std::to_string(ranked[i].first);
    }
    std::string bandText = "tier-one";
    if (bot)
        if (BotGearPolicy::ItemLevelBand const* band = GroupBand(bot))
            bandText = std::to_string(band->low) + "-" + std::to_string(band->high);
    LOG_WARN("module.coa-playerbots.gear",
        "Bot gear: no candidate for '{}' (level {}, class {}, itemClass {}, subclass {}, inventoryType {}, "
        "band {}): {} empty-pool call(s) since the last report, rejected item checks: {}.",
        bot ? bot->GetName() : "?", level, bot ? uint32(bot->getClass()) : 0u, itemClass, subclass, inventoryType,
        bandText, emptyPoolCalls, summary.empty() ? "none" : summary);
    emptyPoolRejects.clear();
    emptyPoolCalls = 0;
}

float PowerScore(Player* bot, ItemTemplate const* item)
{
    bool pvp = bot->InBattleground() || bot->InArena() || bot->GetPlayerSetting("coa.bot.gear", 0).value == 1;
    return (float(ItemPower(item, pvp)) - float(ItemPower(item, !pvp))) * 10.0f;
}

bool PreserveSlot(Player* bot, uint8 slot)
{
    CoaBotPerf::Scope scope(CoaBotPerf::Metric::GearArchive);
    Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
    if (!item)
        return true;
    ItemPosCountVec dest;
    bool const storeInBags = bot->CanStoreItem(NULL_BAG, NULL_SLOT, dest, item, false) == EQUIP_ERR_OK;
    LoadQueue();
    archivedEntries.insert((uint64(bot->GetGUID().GetCounter()) << 32) | item->GetEntry());
    CharacterDatabase.DirectExecute("INSERT IGNORE INTO coa_bot_gear_history (guid,slot,item_guid,entry) VALUES ({},{},{},{})",
        bot->GetGUID().GetCounter(), uint32(slot), item->GetGUID().GetCounter(), item->GetEntry());
    LOG_INFO("module.coa-playerbots", "Bot gear: {} slot {} preserving item {} (guid {}, required level {}, ilvl {}).",
        bot->GetName(), uint32(slot), item->GetEntry(), item->GetGUID().GetCounter(),
        item->GetTemplate()->RequiredLevel, item->GetTemplate()->ItemLevel);
    if (storeInBags)
    {
        bot->RemoveItem(INVENTORY_SLOT_BAG_0, slot, true);
        bot->StoreItem(dest, item, true);
    }
    else
    {
        CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
        // The inventory row is deleted here, but the character row is only written by the trailing
        // SaveToDB, so lock the character row first; the opposite order deadlocks against a
        // concurrent SaveToDB of the same character (see SaveCharacterRowBeforeInventory).
        bot->SaveCharacterRowBeforeInventory(transaction);
        bot->MoveItemFromInventory(INVENTORY_SLOT_BAG_0, slot, true);
        item->DeleteFromInventoryDB(transaction);
        if (item->GetState() == ITEM_UNCHANGED)
            item->FSetState(ITEM_CHANGED);
        item->SaveToDB(transaction);
        MailDraft("Previous companion equipment", "Saved during automatic equipment repair.")
            .AddItem(item).SendMailTo(transaction, MailReceiver(bot), MailSender(bot));
        bot->SaveToDB(transaction, false, false);
        CharacterDatabase.CommitTransaction(transaction);
    }
    return true;
}

namespace
{
std::set<ObjectGuid> probeUnlocked;
}

void SetProbeUnlock(Player* bot, bool unlocked)
{
    if (!bot)
        return;
    if (unlocked)
        probeUnlocked.insert(bot->GetGUID());
    else
        probeUnlocked.erase(bot->GetGUID());
}

bool TrainingLocked(Player* bot)
{
    return bot && !probeUnlocked.count(bot->GetGUID()) && bot->GetPlayerSetting("coa.bot.training_gear", 0).value != 0;
}

void LockTraining(Player* bot)
{
    if (bot)
        bot->UpdatePlayerSetting("coa.bot.training_gear", 0, 1);
}

bool Archived(Item const* item)
{
    if (!item)
        return false;
    LoadQueue();
    return archivedEntries.count((uint64(item->GetOwnerGUID().GetCounter()) << 32) | item->GetEntry()) != 0;
}

void Command(ChatHandler* handler, std::string const& args)
{
    LoadQueue();
    if (args == "status")
    {
        handler->PSendSysMessage(BotStrings::Tr("Bot gear: {} bots pending; one idle online bot per 2 seconds."), pending.size());
        return;
    }
    if (args == "cancel")
    {
        CharacterDatabase.DirectExecute("DELETE FROM coa_bot_gear_queue");
        pending.clear();
        handler->SendSysMessage(BotStrings::Tr("Bot gear: pending repairs cancelled; completed repairs are kept."));
        return;
    }
    if (!args.empty())
    {
        handler->SendSysMessage(BotStrings::Tr("Usage: .fixbotgear [status|cancel]"));
        return;
    }
    if (!LoadCatalogue())
    {
        handler->SendSysMessage(BotStrings::Tr("Bot gear: cannot start without VanityCollection.dbc."));
        return;
    }
    std::unordered_set<uint32> queued(pending.begin(), pending.end());
    std::unordered_map<uint32, bool> botAccounts;
    std::string values;
    if (QueryResult result = CharacterDatabase.Query("SELECT guid,account FROM characters ORDER BY guid"))
        do
        {
            Field* fields = result->Fetch();
            uint32 guid = fields[0].Get<uint32>();
            uint32 account = fields[1].Get<uint32>();
            if (!botAccounts.count(account))
                botAccounts[account] = BotMgr::IsBotAccountId(account);
            if (!botAccounts[account] || !queued.insert(guid).second)
                continue;
            if (!values.empty())
                values += ',';
            values += '(' + std::to_string(guid) + ')';
            pending.push_back(guid);
        } while (result->NextRow());
    if (!values.empty())
        CharacterDatabase.DirectExecute("INSERT IGNORE INTO coa_bot_gear_queue (guid) VALUES " + values);
    handler->PSendSysMessage(BotStrings::Tr("Bot gear: {} bots queued. Busy bots wait; queue survives restarts. Use status or cancel."), pending.size());
}

void Queue(Player* bot)
{
    if (!bot || !BotMgr::IsBotAccountId(bot->GetSession()->GetAccountId()))
        return;
    LoadQueue();
    uint32 guid = bot->GetGUID().GetCounter();
    if (std::find(pending.begin(), pending.end(), guid) != pending.end())
        return;
    CharacterDatabase.DirectExecute("INSERT IGNORE INTO coa_bot_gear_queue (guid) VALUES ({})", guid);
    pending.push_back(guid);
}

void Update(uint32 diff)
{
    LoadQueue();
    if (pending.empty())
        return;
    if (throttle > diff)
    {
        throttle -= diff;
        return;
    }
    throttle = 2000;
    Player* bot = nullptr;
    uint32 guid = 0;
    size_t attempts = pending.size();
    while (attempts--)
    {
        guid = pending.front();
        pending.pop_front();
        bot = sBotMgr->FindBotPlayer(guid);
        if (bot && bot->IsAlive() && !bot->IsInCombat() && !bot->IsBeingTeleported() && !bot->GetTradeData() &&
            !bot->InBattleground() && !bot->InArena())
            break;
        pending.push_back(guid);
        bot = nullptr;
    }
    if (!bot)
        return;
    if (!BotMgr::IsBotAccountId(bot->GetSession()->GetAccountId()))
    {
        CharacterDatabase.DirectExecute("DELETE FROM coa_bot_gear_queue WHERE guid={}", guid);
        return;
    }
    if (!Ready())
    {
        pending.push_back(guid);
        return;
    }
    {
        CoaBotPerf::Scope scope(CoaBotPerf::Metric::GearRepair);
        BotSpawn::RepairGear(bot);
    }
    bool remaining = false;
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            if (!BotAI::IsProfessionTool(item->GetTemplate()) && !Allowed(bot, item->GetTemplate()))
                remaining = true;
    CoaBotPerf::Scope saveScope(CoaBotPerf::Metric::GearSave);
    CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
    bot->SaveToDB(transaction, false, false);
    if (remaining)
        pending.push_back(guid);
    else
        transaction->Append("DELETE FROM coa_bot_gear_queue WHERE guid={}", guid);
    CharacterDatabase.CommitTransaction(transaction);
}
}
