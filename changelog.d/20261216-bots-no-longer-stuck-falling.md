---
area: bots
type: fixed
audience: players
title: Bots no longer stay stuck in a falling state
---
A bot that had once stepped off a ledge was treated as still falling for the rest of its session: it stopped saving spots to walk back to, and the dungeon finder refused to teleport it. Ground contact now clears that state.