---
area: bots
type: fixed
audience: players
title: Companions top up a real player's dungeon finder group
---

A real player who queues for a random dungeon alone now gets companions after a short
wait, instead of the dungeon finder sitting forever because only one person is queued.
`CoaBots.LfgFill.PlayerQueue.Enable` (default 0, off) waits `PlayerQueue.WaitMs`
(default 15000) for a natural match first, then fills the missing tank/healer/DPS from
the online companions and accepts the proposal the core sends. An all-companion
proposal is refused, so companions can only ever join a group that has a real player
in it. Turn the key on where players should be able to run dungeons with companions.
