---
area: bots
type: fixed
audience: players
title: Dead companions walk back to their bodies instead of lying dead for four minutes
---

A companion that died away from its body and released its spirit could stay a ghost for the full
four-minute failsafe: when the navigation mesh had no path to the corpse, the run-back stayed
unfinished while the module kept thinking the ghost was still on its way. Ghosts now count real
movement as progress, walk the last stretch straight to a nearby body when the mesh refuses a
path, and give the body up for a hub if they still cannot reach it. Unreachable corpses come back
in about 20 seconds (4 when the path is outright refused) instead of four minutes.
