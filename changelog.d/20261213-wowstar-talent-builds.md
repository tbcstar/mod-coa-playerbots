---
area: bots
type: changed
audience: operators
title: Companion talent plans come from the published wowstar build library
---

Companion specialization talent plans now load from
`reference/wowstar-talent-builds.json`, a dated copy of the wowstar.online talent
page (70 curated builds, one per specialization, sourced from kami-labs). The file
carries its source URL, site version, fetch date and input hash, the startup log
prints them, and `.botcmd talenttest` shows which build and reference version a bot's
plan came from. `reference/ascensionsidekick-level-builds.json` remains the fallback,
so deleting the new file restores the old plans without a config change.
`tools/import_wowstar_builds.py` regenerates the file and refuses anything that does
not match the published data (count, unique ids, points vs. ranks, source URL).
