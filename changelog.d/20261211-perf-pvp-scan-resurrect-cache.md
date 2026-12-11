area: bots
type: changed
audience: admins
title: World-PvP scans are paced and the resurrection spell is cached per bot
---
Each bot now looks for an engaged player at most every 500 ms instead of on every AI tick
(100/250 ms), and pays the line-of-sight ray once for the chosen target rather than once per
candidate. The retained-target hold (CoaBots.Pvp.TargetHoldMs, default 3000 ms) is longer than
the scan interval, so behaviour is unchanged while standing still or fighting.

BotMgr resolves a bot's resurrection spell once per spellbook revision instead of walking the
spell map on every retry; LearnSpell and RemoveSpell bump the revision, so learned and lost
resurrection spells are picked up immediately. BotTarget and BotResurrect log lines keep their
original frequency and wording.
