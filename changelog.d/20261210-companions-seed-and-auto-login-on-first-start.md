---
area: bots
type: added
audience: admins
title: Companions seed and auto-login on the first start
---
When no companion account is registered, the module now creates the configured number of
random bots and queues them for gradual auto-login, so a fresh server reaches a populated
companion roster without manual `.botcmd` calls. Reused offline bot-hosting accounts are
registered at that point, and real player accounts are still refused.
