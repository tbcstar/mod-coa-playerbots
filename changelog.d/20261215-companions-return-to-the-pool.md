---
area: bots
type: fixed
audience: players
title: Companions come back after a dungeon or battleground instead of staying grouped
---

A companion that filled a dungeon or battleground slot now leaves on its own when the run is
over, so the next group can invite it again. A companion you invited yourself waits
`CoaBots.Pool.PartyLeaveDelaySeconds` (default 600, 0 = at once) after the party ends, and is
re-invitable the whole time.