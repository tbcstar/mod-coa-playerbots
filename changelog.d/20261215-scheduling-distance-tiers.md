---
area: bots
type: changed
added: 2026-12-15
audience: admins
title: Distance-tiered idle scheduling for companions
---

Idle companions now decide less often the farther they are from any real player, instead
of every bot paying the same idle interval. Three config keys control the tiers:

- `CoaBots.Scheduling.NearRangeYd` (default 30): nearest real player inside this radius
  keeps the existing `IdleIntervalMs` decision interval.
- `CoaBots.Scheduling.MidRangeYd` (default 80): inside this radius the companion uses
  `SoloIntervalMs`; beyond it, `FarIdleIntervalMs`.
- `CoaBots.Scheduling.FarIdleIntervalMs` (default 1000 in the shipped config, 0 in the
  code default): the no-player/far interval. **0 turns every tier off and keeps the
  scheduling byte-for-byte equivalent to the previous behaviour** (the far override only
  applied when this key was set, so the nowrap path is the old path).

Combat, battleground, dungeon, protected-group and healing roles keep the combat interval
unchanged; grouped companions keep `IdleIntervalMs`. The tier is refreshed by the same
1 s proximity pass that already computed `nearby`.
