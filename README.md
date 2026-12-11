# CoA Companions (mod-coa-playerbots)

AI companion bots that can play [Conquest of Azeroth](https://github.com/jealous-sound/azerothcore-wotlk-coa)'s
21 custom Ascension classes — built for real dungeon/raid/leveling groups,
not just standing around.

**Status: Live & in active development**, powering bot populations in the thousands on Conquest of Azeroth.

---

## Overview

Unlike standard 3.3.5 bot engines ([NPCBots](https://github.com/trickerer/AzerothCore-wotlk-with-NPCBots) or [Playerbots](https://github.com/mod-playerbots/mod-playerbots)) which only support the original 10 vanilla/WotLK classes, **CoA Companions** is designed from the ground up to natively understand and play Ascension's 21 custom classes and their unique mechanics.

Every companion is driven by a data-driven Utility AI combat engine with strict retail-style specialization rules (one dedicated specialization tree per companion), complete with custom spell priority queues, resource management, triage healing, active tank mitigation, and tactical group awareness.

---

## Screenshots

### Squad
Manage companion roles, fill your group, choose a formation, and issue group or individual commands.

![CoA Companions — Squad tab](docs/screenshots/addon_squad.png)

### Tasks
View guild companions, their professions, and current gathering progress.

![CoA Companions — Tasks tab](docs/screenshots/addon_tasks.png)
![Active gathering tasks and progress](docs/screenshots/addon_task_progress.png)

### Orders
Order gathered materials or crafted items, with search, quantities, and profession filtering for recipes.

![CoA Companions — material orders](docs/screenshots/addon_orders_materials.png)
![CoA Companions — crafting recipes](docs/screenshots/addon_orders_recipes.png)

### Gear
Inspect a companion's equipment and average item level, and set preferred armor and weapon types.

![CoA Companions — Gear tab](docs/screenshots/addon_gear.png)

### Guild Charter
Companions can sign your guild charter.

![Guild charter with companion signatures](docs/screenshots/guild_charter.png)

---

## Supported Classes & Specializations

CoA Companions provides dedicated AI combat profiles for all **21 Conquest of Azeroth classes**, adhering strictly to modern retail WoW 1-tree specialization mechanics:

| Class ID | Class Name | Supported Specializations | Supported Roles |
| :--- | :--- | :--- | :--- |
| **12** | **Barbarian** | Berserker (90), Juggernaut (91) | Melee DPS, Tank |
| **13** | **Primalist** | Totemist (93), Shaman (94), Geomancy (95) | Healer, Melee DPS, Ranged DPS |
| **14** | **Pyromancer** | Firestorm (96), Magma (97) | Ranged DPS |
| **15** | **Chronomancer** | Time (99), Warp (100) | Healer, Ranged DPS |
| **16** | **Cultist** | Void (102), Madness (103) | Ranged DPS |
| **17** | **Tinker** | Engineering (105), Artillery (106) | Tank, Ranged DPS |
| **18** | **Sun Cleric** | Dawn (44), Eclipse (45), Piety (46) | Healer, Ranged DPS |
| **19** | **Witch Doctor** | Shadowhunting (4), Voodoo (5) | Healer, Ranged DPS |
| **20** | **Necromancer** | Blood (7), Bone (8), Decay (9) | Tank, Ranged DPS, Caster |
| **21** | **Felsworn** | Chaos (11), Havoc (12) | Melee DPS, Tank |
| **22** | **Knight of Xoroth** | Annihilation (14), Torment (15) | Tank, Melee DPS |
| **23** | **Guardian** | Sentinel (17), Watcher (18) | Tank, Melee DPS |
| **24** | **Starcaller** | Astral (20), Luminary (21) | Healer, Ranged DPS |
| **25** | **Bloodmage** | Crimson (23), Siphon (24) | Healer, Ranged DPS |
| **26** | **Runemaster** | Arcane (62), Runic (63) | Melee DPS, Tank |
| **27** | **Reaper** | Harvest (29), Scythe (30) | Melee DPS |
| **28** | **Venomancer** | Poison (32), Toxicity (33) | Healer, Ranged DPS |
| **29** | **Stormbringer** | Tempest (35), Thunder (36) | Tank, Melee DPS |
| **30** | **Templar** | Crusader (38), Zealot (39) | Tank, Melee DPS |
| **31** | **Witch Hunter** | Inquisition (41), Purge (42) | Ranged DPS, Melee DPS |
| **32** | **Ranger** | Marksman (47), Survival (48), Beastmaster (49) | Ranged DPS |

---

## Core Systems & Capabilities

- **Data-Driven Utility AI Engine**:
  - HealerEngine: Weighted triage system taking into account missing HP%, incoming damage rate, HoT presence, tank priority, mana efficiency, and emergency burst healing.
  - TankEngine: Active mitigation upkeep, peel rotations for aggro lost to healers/casters, positioning, and taunt management.
  - DpsEngine: Target selection (focus lowest HP, priority adds, skull targets), execute phase burst, resource pools (Mana, Energy, Rage, Focus, Runes, Heat), and cooldown alignment.
- **Client Addon (CoABotUI)**:
  - In-game floating widget for commanding your companion squad without typing GM commands.
  - Formations: Shieldwall, Arrowhead, Circle, Flank, Line.
  - Stances: Aggressive, Defensive, Passive, Assist.
  - Fast commands: Attack Target, Pull, Peel, Hold Position, Regroup.
- **World & Group Integration**:
  - Auto-Dungeon Finder and Battleground queue filler.
  - Smart loot distribution and greed/need rolling.
  - Leveling and zone progression from 1 to 80 with automatic talent allocation per spec build.
  - Racial mount usage and intelligent pathing.

---

## Installation

For a managed Windows setup, use [CoA Server Manager](https://github.com/Corfirean/coa-server-manager) to install or update the server, create companions, and install the client addon.

See [INSTALL.md](INSTALL.md) for the manager walkthrough, manual precompiled installation for repack users, and source build instructions for core developers.

---

## Compared with mod-playerbots

Behaviour in this module was researched against [mod-playerbots](https://github.com/mod-playerbots/mod-playerbots) (the SquidBots/IKE3 lineage). That project is a reference for *what* companions should do, not a code source: this module is `AGPL-3.0-only` while upstream is `GPL-2.0` per its repository metadata, so verbatim code reuse is not license-compatible; behaviour and architecture study is what we take from it.

### Where the two differ today

- **Rotation coverage.** `BotClassRotations.cpp` dispatches 13 custom classes plus 2 dedicated healer branches, and nine `BotClassRotations<Class>.cpp` files hold the per-class profiles. Upstream keeps one strategy class per specialization, so its breadth across specs is wider.
- **Instance play.** Upstream loads instance strategies on entry (`ApplyInstanceStrategies`) and avoids ground AoE (`AutoAvoidAoe`). This module has boss knowledge, dungeon encounter data and an avoidance engine with danger tiers, but no entry-time strategy selection, so pulls and positioning in instances rely on the generic combat layer.
- **Small-unit command vocabulary.** Upstream exposes pull/wait/mark discipline (Rti-style focus marking). Here `BotAI::SetManualCommand` carries a `pullTarget`, but there is no marking or wait-for-tank layer — word-boundary search over `src/` finds only four `pullTarget` references, all in that manual command path.
- **Life flow.** Upstream covers questing automation, mail, auto-trade on item mention, guild tasks and BG/Arena signups. Here trades, guild banking, LFG/BG filling and craft orders exist; questing runs through this module's own open-world layer rather than an RPG engine.
- **Population orchestration.** Upstream defines activity levels (idle bots stay mostly inactive) and level brackets. Here distance-based scheduling exists but is opt-in and off by default.

### Recommended order of work

Ordered by player-visible value per unit of effort:

1. **Complete the rotation coverage** — players judge companions by damage/healing numbers first.
2. **Load instance strategies on entry** — pulls, detours and "don't stand in the fire" are what makes or breaks a dungeon run with companions.
3. **Keep the role mix on target** — a group without a tank or healer is unusable; see the capacity note below on how the current roster drifts towards DPS.
4. **Life-flow conveniences** — need/greed by item level, mail, trade on item mention — small, self-contained, felt every session.
5. **Event broadcasts and level-bracket population** — makes the world feel inhabited and fills battlegrounds.

### What not to copy

- **Code**: `AGPL-3.0-only` here vs `GPL-2.0` upstream — no direct copying; keep behaviour reference only.
- **The whole AI framework or its RPG/quest engine**: both are welded to upstream's own bot registry, database layout and LFG extensions, and would fight this module's `BotMgr` and custom-class system.
- **Upstream default configuration values**: its defaults assume its own activity model. With hundreds of companions on one world thread, each enabled default has to be measured here.

## Capacity and role-mix reference

Measured on an 8 vCPU / 15 GiB host with the test database, single world thread, companions at level 1-60:

| Online companions | `World::Update` P50 / P95 / P99 / max | RSS | worldserver CPU | Available RAM |
|---|---|---|---|---|
| 50 | 1 / 7 / 9 / 20 ms | 4.8 GiB | ~170% | 8.0 GiB |
| 100 | 1 / 7 / 9 / 16 ms | 4.6 GiB | ~185% | 8.1 GiB |
| 200 | 2 / 10 / 20 / 23 ms | 5.0 GiB | ~225% | 7.8 GiB |
| 400 | 4 / 13 / 28 / 34 ms | 5.2 GiB | ~215% | 7.6 GiB |

400 companions fit comfortably on that host. The two things to watch when going higher are the login/spawn burst (see below) and the role mix.

**Role mix.** Role counts are tallied whenever the auto-login queue drains and logged as `BotMgr: online bot roles: <total> total (<tanks> tanks, <healers> healers, <dps> dps, <other> other)`; read the last line with `grep 'online bot roles' logs/Server.log | tail -1`. Spawning new companions does not re-balance the existing roster, so a population grown from an early DPS-heavy batch stays DPS-heavy — a measured 400-bot population settled at 42 tanks / 25 healers / 332 DPS. Balancing needs either a re-role pass or a spawn policy that prefers tanks and healers while the mix is short.

**Login/spawn bursts and deadlocks.** Creating and logging in companions in large batches produces `[1213] Deadlock found when trying to get lock` errors on `character_inventory` (`REPLACE INTO ... (guid, bag, slot, item)`) and `characters` (`UPDATE characters SET ...`): concurrent equipment writes for adjacent character ids overlap their InnoDB gap locks under MySQL's default `REPEATABLE-READ`. Measured: ~10 deadlocked writes when 50 companions log in at boot, 45-55 when 30+ characters are created and logged in per burst. The affected statements are retried by the caller and the session survives, but the writes are lost, so batch sizes for creation and login should stay small, or the characters database should run `READ-COMMITTED` (or the write path should be serialized).

---

---

## Documentation

- [INSTALL.md](INSTALL.md) — Detailed setup, installation and troubleshooting guide.
- [AGENTS.md](AGENTS.md) — Technical context and conventions for core developers and AI assistants.
- [docs/capabilities.md](docs/capabilities.md) — Deep-dive into implemented behaviors and systems.
- [docs/addon-protocol.md](docs/addon-protocol.md) — Wire protocol specifications for client-addon communication.
- [docs/architecture.md](docs/architecture.md) — High-level architecture and core integration strategy.
- [docs/core-patches.md](docs/core-patches.md) — Required core patches and diff rationale.

---

## License / Attribution

This project is free software under the [GNU Affero General Public License v3.0](LICENSE) (`AGPL-3.0-only`), matching the
AzerothCore module convention used in the source headers.

Builds on research into [mod-playerbots](https://github.com/mod-playerbots/mod-playerbots) (GPL-2.0, per AzerothCore conventions) and [azerothcore-wotlk-coa](https://github.com/jealous-sound/azerothcore-wotlk-coa). All custom class combat profiles and utility AI engines are original works developed specifically for Conquest of AzerothCore project.

See [bot equipment rules and gradual repair commands](docs/bot-gear.md) for `.fixbotgear`.
