---
id: BUG-1786
title: "Space Rivals Privacy & Isolation: Galaxy map & F9 Space page bypass Fog of War (DESIGN-01), War rivals gift/trade/defend raids (SPACE-04/05), legacy Rivals captain save leak (SPACE-19), diplomacy active check (SPACE-20), finale K_STATE Chronicle credit (SPACE-22)"
status: open
kind: bug
stage: Space
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (DESIGN-01, SPACE-04, SPACE-05, SPACE-19, SPACE-20, SPACE-22)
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
1. DESIGN-01 (`space_map.cpp:1410-1513,1732-1804`): Galaxy Map draws enemy homeworlds/colonies/ships/edge-arrows and F9 Space page prints enemy locations, colony counts, spice, and cities in Space Rivals.
2. SPACE-04 (`space_trade.cpp:559,935,1053`): Neutral/War rivals can gift tools and sell spice at enemy colonies.
3. SPACE-05 (`space_allies.cpp:1707,2008`): Neutral/War rivals receive enemy raid alerts and can send `K_DEFENDED` on enemy raids.
4. SPACE-19 (`own_captain.cpp:88,173,290`): legacy F9 Rivals skips captain `save_start`/`put_back`.
5. SPACE-20 (`space_diplomacy.cpp:1215,1396,1455`): checks only `spaceext::rivals()`, ignoring `spacerivals::active()`.
6. SPACE-22 (`space_finale.cpp:658-681`): `K_STATE` `F_ENTERED` skips `spacerivals::on_core_entered` and ignores `can_alert`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Filter non-allied peers in `space_map.cpp` `draw_map()` & `rows()`, `space_trade.cpp` gift/sell/handlers, and `space_allies.cpp` raid alerts/defends using `spacerivals::can_jump_to_partner(id)`; gate `own_captain` save/put_back on `spacerivals::active()`; check `spaceext::rivals() || spacerivals::active()` in `space_diplomacy.cpp`; credit Chronicle & filter alerts in `space_finale.cpp`.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
