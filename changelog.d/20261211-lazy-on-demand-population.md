---
area: bots
type: added
audience: admins
title: On-demand population: companions only log in when a player actually waits
---
`CoaBots.Adaptive.TargetOnline = 0` now means "on demand" instead of "resident roster":
nothing is raised at startup, a batch is pulled after a real player has waited
`CoaBots.Lazy.LfgWaitSeconds` in LFG or `CoaBots.Lazy.BgWaitSeconds` in a battleground
queue, and companions nobody is using are logged out again after `CoaBots.Lazy.IdleSeconds`.
The player is told once via `CoaBots.Lazy.NotifyText`. Raising stays on the existing
auto-login batch path and its `coa_bot_accounts` registry guard; `MaxBotsPerDemand` and
`MaxOnlineHardCap` bound each pull, and when the pool is still busy at the deadline the
request is retried every `CoaBots.Lazy.RetrySeconds` instead of being dropped after one
miss. `AllowManualSpawn` decides whether `.botcmd`
spawn*` still works. Setting `TargetOnline` above 0 restores the previous resident
behaviour and disables every `CoaBots.Lazy.*` key.
