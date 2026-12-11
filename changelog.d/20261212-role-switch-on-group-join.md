---
area: bots
type: changed
audience: admins
title: Role switching now happens only when a companion joins the party
---
The 10-second scan is gone. When a real player's party is missing a tank or healer, the one
companion that can fill the gap is switched once, at the moment a member joins (spec, optional
gear refit, roster row), and remembered as switched in that group: joining again, or the next
join, does not switch the same bot twice. Leaving the party never fills the gap, and a companion
that joins while in combat is skipped until the next join. Off by default: set
`CoaBots.RoleSwitch.Enable = 1` to try it; `CoaBots.RoleSwitch.GearRefit` stays 0 unless you also
want the one-time gear refit. `CoaBots.RoleSwitch.MaxPerCycle` no longer exists.
