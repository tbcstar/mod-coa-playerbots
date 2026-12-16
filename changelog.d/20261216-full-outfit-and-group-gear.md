---
area: bots
type: fixed
added: 2026-12-16
audience: players
title: Levelling companions wear a full outfit, and level-60 companions match their party leader
---

Two equipment problems are fixed:

**Below level 60, every slot is filled.** Companions used to come out of a spawn wearing
heirlooms only where a heirloom existed for the slot, so neck, back, wrist, waist, hands,
rings, trinkets, off hand and ranged were usually empty (on the test realm 985-1361 of 1792
companions had no back, ring 2, hands and so on). The levelling pass now keeps the heirloom
where the bot has one and fills every remaining slot with a level-appropriate green or blue
piece, then closes any still-empty slot with the closest item its level can wear, widening the
search until it finds one. Two slots stay empty on purpose: the shirt (slot 3) and the tabard
(slot 18) are cosmetic and carry no stats. Off hand and ranged are worn where the class and
the weapon allow it — a companion with a two-hander keeps its off hand empty.

**Level 60 companions are dressed by their group.** A level-60 companion that joins a party or
raid is re-dressed against its leader's average item level plus 10 to 15, so the group sees the
tier it expects instead of a fixed baseline. Three config keys control it:

- `CoaBots.GroupGear.Enable` (default 1): off restores the previous behaviour.
- `CoaBots.GroupGear.OnGroupJoin` (default 1): record only when off.
- `CoaBots.GroupGear.OnlyRealPlayerGroups` (default 1): 0 also dresses companions that join an
  all-companion group, using the companion leader's item level.

The pass runs on the moment a companion joins and when the party leader changes; it is keyed to
group and leader item level, so a re-invite, a reload or another member arriving does not
re-roll an outfit that already fits. Leaving a group changes nothing — the outfit that group
asked for stays on until the next group re-dresses the companion. The band a group pass rolls
is allowed to pick items above the tier-one ceiling, because the level-60 epic adjustment
(item level minus 13) would otherwise cap a full set at an average of 79 and make the +10..15
window unreachable for a well-geared leader.