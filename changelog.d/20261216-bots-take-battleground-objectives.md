area: bots
type: fixed
audience: players
title: Companions now take battleground bases and flags
---
Companions in Arathi Basin, Warsong Gulch and Eye of the Storm now walk to the objective and click it instead of only standing next to it: an Arathi Basin banner is taken with the same click a player sends, a Warsong Gulch flag is picked up and carried home, and a companion that is taking a base or carrying a flag keeps doing that instead of turning away to fight, which is why teams used to leave a base the moment they had contested it.

A companion that still has a base to take or a flag to move now walks there instead of chasing the first enemy within 30 yards, which used to pin a whole team in the middle of the map; it still answers whoever attacks it and enemies at arm's length. Server owners can turn that priority back off with `CoaBots.BattlegroundAI.ObjectivePriority = 0`, and the objective actions themselves with `CoaBots.BattlegroundAI.Capture = 0` (the companions then only walk to the bases, as before); the older 8 second "Opening" cast stays available through `CoaBots.BattlegroundAI.OpeningSpell = 1`, and `CoaBots.BattlegroundAI.Log = 1` prints one line per goal step and its result.