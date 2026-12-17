---
area: bots
type: fix
audience: users
title: WSG hunt attribution separates a relation gate from an acquisition gate
---

The hunt branch now prints one BG hunt-check line per bot per 30 s with the carrier's team,
the distance, IsHostileTo, whether the carrier is alive, whether it is a valid attack target,
the bot's victim and combat state, and the acquisition allowance. A team piling onto the enemy
carrier at 0 yd with ictim 0 combat 0 acq 0 means the objective gate never allowed the fight
to start; el 0 or tk 0 means the target itself was refused.
