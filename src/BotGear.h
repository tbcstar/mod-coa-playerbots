#ifndef COA_BOT_GEAR_H
#define COA_BOT_GEAR_H

#include "Define.h"
#include <string>

class Player;
class Item;
class ChatHandler;
struct ItemTemplate;

namespace BotGear
{
bool Ready();
bool TrainingLocked(Player* bot);
// Dungeon probe (training server only): lets a dedicated bot act like a normal one until the probe ends, in memory only.
void SetProbeUnlock(Player* bot, bool unlocked);
void LockTraining(Player* bot);
bool ArmorProficiencyAllowed(Player* bot, ItemTemplate const* item);
bool Allowed(Player* bot, ItemTemplate const* item);
bool AllowedAtLevel(uint8 level, ItemTemplate const* item);
// Bots below BotGearPolicy::HeirloomLevelCap wear heirlooms only (never normal gear), so both the
// "is this piece acceptable" checks and the heirloom picker go through these two.
bool IsHeirloomOnlyLevel(uint8 level);
bool AllowedHeirloom(Player* bot, ItemTemplate const* item);

// Level-cap group dressing: while a bot is in a party its outfit targets a band derived from the
// leader's average item level instead of the fixed tier-one band, and that band has to stay in force
// for every later repair/refit pass so the group outfit is not stripped back. Stored per bot for
// exactly that reason; leaving a group deliberately leaves it alone.
void SetItemLevelBand(Player* bot, uint32 low, uint32 high);
void ClearItemLevelBand(Player* bot);
bool HasItemLevelBand(Player* bot);

void EnsureProficiency(Player* bot, ItemTemplate const* item);
float PowerScore(Player* bot, ItemTemplate const* item);
bool PreserveSlot(Player* bot, uint8 slot);
bool Archived(Item const* item);
void Queue(Player* bot);
void Command(ChatHandler* handler, std::string const& args);
void Update(uint32 diff);
}
#endif
