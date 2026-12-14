---
area: bots
type: fixed
audience: players
title: Random companion runs now include their tank and healer minimum
---
`CoaBots.SpecBalance.MinTankCount` and `MinHealerCount` only shaped the spec a companion picked at
login, so a random spawn of 50 bots at 20% could finish several tanks and healers short of them.
Each random run now counts the roles it has already created and keeps rolling the missing role
until the floor is met -- with the defaults, about 10 tanks and 10 healers per 50 bots -- and the
run's closing log line reports the real tank and healer counts. Bots summoned outside a random run
keep the historical percentage roll.
