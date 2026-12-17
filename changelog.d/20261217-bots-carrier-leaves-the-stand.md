---
area: bots
type: fix
audience: users
title: WSG carriers stop idling on their stand when their own flag is out
---

A Warsong Gulch carrier whose own flag was in enemy hands stood on its own stand and could not
score: the whole 400 s sample showed both carriers camping their stands at 0-0. The carrier now
announces carrier-waits-own-flag (once per 30 s), leaves the stand and hunts the player holding
its own flag, and falls back to holding the room entrance 8 yd off the stand when that player is
gone. Non-carriers log hunts-the-enemy-carrier in the hunt branch so a match where nobody
reaches the carrier can be told apart from a branch that never ran.
