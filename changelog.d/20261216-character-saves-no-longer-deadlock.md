---
area: bots
type: fixed
audience: admins
title: Character saves no longer deadlock with bot gear and mail saves
---
The server could log "Deadlock found when trying to get lock" when a character's inventory was saved at the same moment another save moved items in or out of that character, and one of the two saves was rolled back. Both orders now take the character's own row first, so the errors stop.