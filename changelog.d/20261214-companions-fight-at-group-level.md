---
area: bots
type: fixed
audience: players
title: Companions invited to a player group fight at that player's level
---

A companion invited into a real player's group is synced to that player's level on the
2-second maintenance sweep instead of staying at its own (usually 60) level; the sync is
reverted, talents and gear queued again, when the group no longer has a real player in
it. Only accounts in `coa_bot_accounts` are touched, battlegrounds/arenas are skipped
(brackets decide the fight), and a bot already at the group's level is left alone.
