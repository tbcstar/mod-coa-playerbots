---
area: bots
type: changed
added: 2026-12-11
audience: players
title: Companions now carry Chinese names with the surname 时光
---

Every newly created companion character is now named "时光" plus an ordinary two-character
given name (225 combinations, 4 characters / 12 UTF-8 bytes). Character creation still runs
the core `CheckPlayerName` validation before the clone is inserted, so the names stay legal
on this realm (StrictPlayerNames = 0, MinPlayerName = 2). The per-race lore-name pools remain
only as a fallback for a realm whose strict-name setting rejects East Asian characters.
