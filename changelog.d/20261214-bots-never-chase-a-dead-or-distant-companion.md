---
area: bots
type: fixed
audience: players
title: Bots no longer run off to a companion that died or strayed, and far regrouping is only the teleport
---
A bot that died (or stalled) at a doorway kept the mobs it had pulled there, and every other
companion in the party inherited that fight and walked back into the doorway -- the whole party
died there. A companion's position, and the fight it dragged in, is now only taken as a movement
target while the companion is alive and within `CoaBots.Follow.MaxLeadDistance` yards (default
40) of the party leader; otherwise the bot holds its position or keeps following the leader. The
same rule now covers the healer walking over to top somebody up.

Open world only: dungeons, raids and battlegrounds keep their own pulling and regrouping rules.

Long-distance regrouping stays an explicit command. The CoABotUI button "传送到我这" teleports
the bots to the player (it never asks them to run), and it is now the only way to bring a far
bot back.

Set `CoaBots.Move.IgnoreAllyAnchors = 0` to get the previous behaviour back, or
`CoaBots.Follow.MaxLeadDistance = 0` to keep only the "never chase a dead companion" part.
