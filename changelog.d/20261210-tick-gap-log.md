---
area: bots
type: added
audience: admins
title: Optional server-side tick-gap log for lag reports
---

`CoaBots.Perf.TickGapLogMs` (default 0 = off) writes one `module.coa-playerbots`
line, `WorldTickGap <ms> ms (online bots <n>)`, whenever the world tick waited
longer than the threshold. It is meant for confirming or rejecting a lag report
from the server side without rebuilding; it is not a performance histogram.
