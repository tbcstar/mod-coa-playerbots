---
area: bots
type: changed
audience: players
title: Player bots fill every wearable gear slot instead of chasing the item level target
---

A player bot no longer refuses a piece because its item level is far from the outfit it aims for.
Every slot the class can wear gets filled from the pool, item level only orders the choice (the
nearer the target, the better), and a worn piece is never traded down for a weaker one. When a
slot ends up 15 or more item levels above that target the server logs one line per re-dress,
`gear-over-target bot 'NAME' slot HANDS item 12345 ilvl 226 vs target 68 delta +158`, and an
empty slot still warns with the reason each candidate was refused.