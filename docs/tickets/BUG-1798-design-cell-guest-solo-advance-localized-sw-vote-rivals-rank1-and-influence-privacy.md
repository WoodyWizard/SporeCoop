---
id: BUG-1798
title: "Vote, Rivals Race & Privacy: Cell Guest advances alone when switch_vote=0 (DESIGN-05), Rivals Influence Protect/SmoothOver/TurnAgainst & timer privacy leaks (DESIGN-07), Civ SW vote editor-skip broken in non-English (DESIGN-08), #1 winner lost on disconnect (DESIGN-11)"
status: open
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (DESIGN-05, DESIGN-07, DESIGN-08, DESIGN-11)
role: both
versions: 0.8.7.4
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related:
---

## Report
1. DESIGN-05 (`vote.cpp:1245,1426`): Cell Guest advances alone to Creature in Cell Rivals or when `core.switch_vote` is off.
2. DESIGN-07 (`rivals.cpp:923,2268`): `Protect`/`SmoothOver`/`TurnAgainst` broadcast to uninvolved rivals, and Rivals UI shows exact remaining protection seconds of enemy NPCs.
3. DESIGN-08 (`vote.cpp:1791`): Civ superweapon editor-skip checks English `'superweapon'` in localized `g_vote.text`, failing in RU/HU/ES/ZH.
4. DESIGN-11 (`rivals_logic.h:894-975`): `RaceState::clear_player` leaves `rank1_claimed = true` when #1 disconnects during catch-up, demoting remaining winner to #2.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Always block Cell Guest local stage advance in `HostWorld::Same`; unicast `Protect`/`SmoothOver` to actor, restrict `TurnAgainst` to `(actor, rival_id)`, and hide non-ally protection countdowns; add explicit `bool skip_editors` flag to `Vote`; reset `rank1_claimed` (or promote #2) when #1 disconnects in `RaceState::clear_player`.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
