---
area: bots
type: feature
added: 2026-12-10
audience: admins
title: Adaptive companion population
---

Companions now self-scale around a target online count. Below the low watermark the
manager queues offline registered companions for auto-login (through the existing
`coa_bot_accounts` auto-login path, batched by `AutoLogin.BatchSize`/`BatchIntervalMs`);
above the high watermark it logs a few idle companions out, preferring DPS over support
over tank/healer and the newest logins over long-lived ones, and never touching a
companion that is grouped, in a battleground, in combat, teleporting, in the dungeon
finder, protected, or too recently logged in. A cooldown plus low/high watermarks keep
it from flapping. `CoaBots.Adaptive.Enable` defaults off; `TargetOnline` (50),
`LowWatermark`/`HighWatermark` (0 = 80%/120% of the target), `CheckIntervalMs`,
`MaxLoginsPerCycle`/`MaxLogoutsPerCycle`, `CooldownMs` and `LogoutMinOnlineMs` are all
configurable. Real players are never counted or touched.
