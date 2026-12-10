---
area: bots
type: changed
audience: admins
title: Companions default to 50 online
---
`CoaBots.RandomSpawn.DefaultCount` now defaults to 50 and `CoaBots.AutoLogin.MaxCount`
to 50, so a fresh server seeds and keeps about 50 companions online: enough to fill
5-man dungeon groups and 10/15-man battleground brackets. Keep `DefaultCount` at or
below `MaxCount`: freshly seeded bots log in at creation, which the max-count cap does
not limit, so a larger seed count would exceed the intended online size. The new
`SpecBalance.MinTankCount`/`MinHealerCount` floors (both 10) are applied where a bot's
specialization is actually chosen (`BotTalentBuilds`), so a 50-bot deployment fills those
guaranteed tank/healer slots before the percentage weighting hands out DPS; raise
`SpecBalance.TankTargetPct`/`HealerTargetPct` (both default to 20) for a richer tank and
healer mix.
