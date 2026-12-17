---
area: bots
type: fix
audience: users
title: WSG flag carriers walk the last stretch straight at their stand
---

A Warsong Gulch carrier that stalled within sight of its own flag stand (measured at 5.7 yd
with moving 0) never stepped into the capture area trigger. Carriers inside 12 yd now walk
straight at the stand instead of through the flag-room lane's checkpoints, and log one
carrier-final-leg, carrier-final-leg-blocked or carrier-at-stand line per stint so the
delivery step is visible in the battleground goal log.
