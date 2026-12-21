---
id: BUG-1692
title: "Rivals Privacy & IP Masking: arrows/minimap leak enemy positions, live 3D RTS mouse cursors visible in Civ/Tribe Rivals, exact enemy economy/HP/nest distance leaked, and incomplete IP masking"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 01:16:12, 01:36:12, 02:56:04, 03:24:35, 03:32:36, 03:43:34) + VOD Cluster Expander 2
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: c51d194c, 2e1e876c, b2d3e9d0
tests: ui_privacy_i18n, rivals_cell, rivals_civ, tests/rivals_tests.cpp, tests/text_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1572, BUG-1691, BUG-1693
---

## Report
Four Rivals privacy and streamer-mode leaks verified on `main` (`0.8.6`):
1. **Partner directional arrows & minimap blips leak Neutral/War enemies across ALL 5 Rivals stages (`settings_core.h:107-112`, `coop.cpp:1693-1736`, `find.cpp:244-248`, `i18n.h:700-703`, VOD `01:36:12`, `03:24:35`):** `off_in_rivals` is `false` (directly contradicting all non-EN tooltips promising `"(в режиме Соперники всегда выключено)"`), and `find_targets()` never filters out `!rivals::allied(me, id)` enemies.
2. **Live 3D RTS mouse cursors & cursor nametags leak enemy pointer position in Civ Rivals AND Tribe Rivals (`puppets.cpp:852-890`, `coop.cpp:1818-1839`, VOD `03:32:36`, `03:43:34`):** `rts_spawn` renders opponent mouse cursors unconditionally for Neutral/War rivals, and `coop.cpp:1818` only suppresses cursor nametags in `kTribe`, not `kCiv`.
3. **Exact opponent economy, resources, nest distance, and HP leaked in Rivals across all 5 stages:** `rivals.cpp:1663-1677` & `civ_rivals.cpp:3239, 3242` (exact Sporebucks `§106528`, Tribe food/members, Space stars/allies/core-dist, Cell/Creature DNA), `cell_rivals.cpp:910`, `creature_rivals.cpp:2415-2421` (exact enemy nest `dist_m`), `space_rivals.cpp:2704-2706`, and `coop.cpp:1834-1835` (`tag_hp` leaks enemy `hp/max_hp`).
4. **Remaining IP-masking inconsistencies beyond `4f4d33c3`:** `coop_ui.cpp:784, 810, 1258-1260, 1794, 1829, 1845` check `g_hide_ip` only instead of `mask_ip_now()`, `coop_ui.cpp:3680-3681` uses different prefixes than `2183`, and `session_glue.cpp:1604` prints partial `ep.masked()` in lobby chat even when `g_hide_ip` is ON.

## Root cause
- Missing `!rivals::allied(me, peer)` privacy filters in `find_targets()`, `puppets.cpp:852`, Rivals F9 UI tables, and `coop.cpp:1834`; inconsistent `mask_ip_now()` usage.

## Fix
- Added Rivals fog-of-war filters (`should_show_partner_locator()`, `should_show_rival_stats()` in `mods/coop/rivals_logic.h`, `rivals_partner_visible()` in `mods/coop/coop.cpp`, `c51d194c`) hiding Neutral/War arrows, minimap blips, Civ RTS cursor nametags, enemy exact HP tags, and exact enemy economy/resources across all 5 Rivals stages (`mods/coop/rivals.cpp`, `settings_core.h`).
- Hid non-allied 3D RTS cursors in Civ/Tribe Rivals (`mods/coop/puppets.cpp`, `385318f7`, puppet status refined in `b2d3e9d0`) and exact enemy nest distances in Creature Rivals (`mods/coop/creature_rivals.cpp`, `87a24c3f`).
- Unified all IP display/edit/lobby-chat masking through `coop_ui::mask_ip_now()` and `i18n::mask_ip_address()` in `mods/coop/coop_ui.cpp` and `mods/coop/session_glue.cpp` (`c51d194c`).
- Verification scope: New C++ unit tests in `tests/rivals_tests.cpp`, `tests/text_tests.cpp` (`c51d194c`), and `tests/creature_rivals_tests.cpp` (`87a24c3f`) + `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `ui_privacy_i18n`; `145728` `rivals_civ`; `150122` `rivals_cell`, arrow check updated in `b2d3e9d0`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (ui_privacy_i18n), out/lab/20261209-145728 (rivals_civ), out/lab/20261209-150122 (rivals_cell).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and VOD Cluster Expander 2 audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
