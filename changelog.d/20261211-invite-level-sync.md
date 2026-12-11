---
area: bots
type: added
audience: players
title: Companions match the group leader's level
---
When a companion joins a player's group through a normal group invite, the companion's level follows the group leader and returns to its own level when the group breaks up. A restart while the companion is synced no longer leaves it at the borrowed level: the last own level is kept in `coa_bot_own_levels` (characters DB).
