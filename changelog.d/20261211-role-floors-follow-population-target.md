area: bots
type: changed
audience: admins
title: Role floors decompose from the population target, so 400 bots split 100/100/200
---
CoaBots.SpecBalance.MinTankCount and MinHealerCount are now applied against
CoaBots.Adaptive.TargetOnline instead of being independent absolute counts. The split always sums
to the target: target 400 with floors 100/100 gives 100 tanks + 100 healers + 200 DPS. A floor
larger than the remaining population is clamped (tank floor first, then healer) and never
overshoots the target.

The population never shrinks to satisfy a floor: when a bot's class has no spec for its planned
role slot, the slot rolls to the next role in Tank -> Healer -> DPS order and the roll is logged
(CoaBotSpec). The percentage weighting (TankTargetPct/HealerTargetPct) still shapes the bots
beyond the floors. Defaults are unchanged: TargetOnline 50, floors 10/10.
