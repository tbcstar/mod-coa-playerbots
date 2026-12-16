---
area: bots
type: fixed
audience: players
title: Warsong Gulch bots walk to the flag stand instead of stopping at the door
---

Warsong Gulch bots used to give up about twenty yards short of the flag stand, in the fight that gathers at the base door.
Long flag runs now go in three stages, and every stage names itself: first up the ramp of the room being entered, then to the
floor below the ramp, then to the stand. The ramp stage exists because the map mesh puts the room entrance above floor height:
a waypoint at floor level under the ramp left the bot pushing at the wall below it while the walk still reported progress.

In a flag battleground a bot with a flag to reach also stops starting fights of its own: it answers whoever attacks it and
keeps walking, where a bot that stayed on the objective used to stop for any enemy within thirty yards.

Each stage leaves at most one line every 30 seconds instead of stalling silently: `step goal-waited leg=<ramp|floor|target>
why=far-from-flag` while the flag is still far out, `step leg-blocked leg=<...> why=blocked-by-no-path` when the walk is refused,
and `step leg-stalled leg=<...>` when the walk is accepted but the distance to that stage does not change. A refused or stalled
stage rotates a 4-yard side step instead of standing at the threshold.A stalled stage is now measured against the stage the bot is walking to, and the floor and ramp stages no longer reset on every server tick: the lane used the basin node's instance id to decide when to reset, which is never set on the flag path, so each tick started the lane over and a stall could never be recorded.
The stall and refusal lines now carry moving and mounted, so a walk that is reported as in progress but is not actually moving can be told from a walk that is dispatching movement.
