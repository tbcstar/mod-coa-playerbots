---
area: bots
type: fixed
audience: admins
title: Companion roster rebalance converges on the declared size
---
`.botcmd rolesrebalance` now leaves `coa_bot_role` holding exactly the rows its plan names. Before,
it only overwrote the rows it kept, so a smaller roster (100/100/150) inherited every extra row a
bigger run had written -- on 253 the table ended at 409 rows instead of 350 -- and a class that had
been excluded since (`CoaBots.ExcludedBotClasses`) kept the rows an older build wrote for it. The
command now deletes every row outside the plan in the same synchronous pass and forgets those guids
in the role cache, so a second real run changes nothing at all. It also reports the plan and the
resulting table side by side and logs `NOT CONVERGED` when the two disagree; an empty plan is
refused instead of wiping the table. The `coa_bot_role_backup` snapshot it takes holds the plan rows
it is about to rewrite, not the rows the run removed, so a deleted row is recoverable from the server
log alone.
