---
area: bots
type: fixed
audience: admins
title: Only characters in the companion registry can be driven as bots
---
Whether a character may be driven as a bot is now decided from the companion account registry and the spawned-character table instead of from the account name prefix, at login, command entry points and the spawn guard. An account that is not in the registry is refused with a `[botguard]` log line even if its name matches the configured prefix.
