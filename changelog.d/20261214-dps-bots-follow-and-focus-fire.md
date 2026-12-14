---
area: bots
type: fixed
audience: players
title: Damage bots follow you and focus fire instead of running off on their own
---
Each damage bot used to score the nearby enemies for itself and go after whichever looked most
threatening, so four bots could end up fighting four different mobs in four different places --
the "the DPS ones run all over the place" complaint. A grouped damage bot now fights the one
enemy the group is on: the leader's target first, then the tank's, then whatever most of the
party is already attacking. A focus target is held for 1.5 seconds before switching, and a bot
with nothing to focus stays where it is rather than going to find a fight.

Out of combat a grouped damage bot only follows the leader: it takes no errand of its own, no
long walk to a corpse, and no PvP fight with a flagged player it happens to spot. The tank,
the healer and the leader of a bot-only party keep their own rules, and retaliating or moving
in to heal still works.

Set `CoaBots.Dps.FocusFire = 0` to get each bot picking its own target back, or
`CoaBots.Dps.FollowOnly = 0` to let grouped bots roam out of combat again.
