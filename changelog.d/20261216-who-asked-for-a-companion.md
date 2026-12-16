---
area: bots
type: changed
audience: admins
title: Server log records who asked for a companion to appear or vanish
---
A companion that appears or vanishes without a trace is now traceable: every `.bot spawnbot` and `.botdespawn` writes one line naming the bot's guid and the account that issued it.