---
area: bots
type: fixed
audience: server-owners
title: Excluded bot classes can no longer be spawned, and purgeexcluded can delete them
---

A class listed in `CoaBots.ExcludedBotClasses` / `AiPlayerbot.ExcludedBotClasses` is now refused at
the single spawn entry point: `.botcmd spawnbot`, the offline branch of `.botcmd freshen`, invite
helpers, and dungeon or battleground fill all stop before a login is queued.

`purgeexcluded` keeps its old behaviour (leave party, log out, drop the roster row) and gains a
`delete` argument that also hard-deletes the matching companion characters, so an excluded class
can be removed from the realm completely instead of lingering on disk.