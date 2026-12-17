---
area: bots
type: changed
audience: admins
title: Battleground object clicks now say why they did nothing
---

A battleground bot could stand on the enemy flag stand for a whole match while
`picked-up-enemy-flag` stayed at zero, and nothing in the log explained it. The
click helper had four early returns â€?object not spawned, more than ten yards
away in three dimensions, `CanUseBattlegroundObject()` false, and an ineffective
`GameObject::Use` â€?and every one of them answered `false` silently.

Each attempt now writes one throttled line with the answer already in it:

- `BG object attempt bot <name> purpose <wsg-pickup-enemy|wsg-return-own|...> entry <e> type <t> outcome <refused|use> why <not-spawned|dist3d-gate|can-use-false|dispatched> dist3d .. dist2d .. dz .. spawned <0|1> gostate <n> flagState my <n> enemy <n> canUse <0|1> mounted <0|1>`

When the gates passed, the click was dispatched and the flag still did not move,
the handler is called directly once and the line becomes `handler-call taken <0|1>
dist3d .. dist2d .. dz ..`: the handler returns `void` in this fork
(`Battleground.h:528`), so the flag state before and after is the only observable
effect. Three distances are kept deliberately â€?planar and vertical are separate
questions, and the planar-only gate in the caller (`xy <= 9`, `dz <= 4`) must not
hide the three-dimensional distance that used to refuse the click.

Lines are throttled to one per bot per two seconds, so a stand-off in the flag
room costs a handful of lines rather than one per tick.