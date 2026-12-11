---
area: bots
type: fixed
audience: players
title: Companions no longer crash the server when their follow target disappears
---
Companion movement now re-resolves its follow target from the stored GUID every tick, so a leader or tank who despawns, dies out of sight or leaves the world is simply not followed for that tick instead of being written into the movement generators as a stale pointer. Fixes the intermittent worldserver crash (unordered_set insert inside MoveFollow reached through the follower movement path) that could hit grouped companions after a player returned to character selection.
