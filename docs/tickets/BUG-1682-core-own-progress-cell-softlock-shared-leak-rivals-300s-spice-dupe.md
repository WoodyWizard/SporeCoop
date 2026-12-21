---
id: BUG-1682
title: "Core & Sync: own_progress 3-4p Cell leave softlock (g_left_food) & g_bank leak, shared.cpp cross-world leak, rivals 300s leave softlock, 3-4p spice dupe, and wsync/worldobj gaps"
status: fixed
kind: desync
stage: All
reported: 2026-12-09
source: Cluster C & D audits + YouTube VOD (-xqGYWL9n-Q 01:10:39 Cell softlock after Guest 2 disconnect)
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: d6efb74c, c51d194c, 83de8e81, f9f4b22c
tests: rivals_core, rivals_cell, space_coop, tests/rivals_tests.cpp, tests/core_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1567, BUG-1569, BUG-1603, BUG-1661
---

## Report
Cross-world, disconnect, 3-4p race, and `wsync`/`worldobj` sync defects:
1. **`own_progress.cpp` permanent 3-4p Cell level-cap softlock on Guest disconnect (`own_progress.cpp:144, 167, 614-618, 873-894, 913-919`):** Confirmed live on YouTube VOD after Guest 2 disconnected at `01:10:39`! `g_left_food[id]` has no expiration timeout and no `kWorldChange` cleanup, permanently capping all remaining players at Level 1. Also `g_bank` is never cleared in `on_session_end()` or `kWorldChange`, leaking banked Cell food into new saves.
2. **`shared.cpp` lacks `kWorldChange` hook (`shared.cpp:153, 304-319, 367-376, 475`):** Unscoped Host `r.owed` and unreset Guest `r.led` leak Tribe food / Civ money / Space money across different saves.
3. **`rivals::on_player_leave()` skips `race.on_player_leave()` when `rem_active < 2` (`rivals.cpp:1026-1031`, `rivals_logic.h:867-909`):** When the last Guest leaves after Host finished `#1`, `catchup_active` stays `true` for up to 300 s, blocking Host from advancing (`vote.cpp:1020, 1268`).
4. **`space_planets.cpp` `K_SPICE_TAKEN` 3-4p spice duplication & concurrent absolute-value race (`space_planets.cpp:200-256, 603-620`):** When Host is in Editor/GA, Guest 1's `K_SPICE_TAKEN` is queued without notifying Guest 2/3 (2x-3x spice dupe), and concurrent pickups send absolute `left[i]` instead of deltas.
5. **`wsync.cpp` & `worldobj.cpp` sync gaps:** `wsync` row 14 `herd_evo` packs `extinct` bit `0x200` (`wsync.cpp:1181`) but `s_herd_evo` (`1221-1255`) ignores it; `worldobj.cpp:448-478` `herd` lacks `creature_rivals::herd_owner()` exclusion and only syncs `0->1`; `wsync` `civ_money` (`774-807`) omits Host's rival wealth; `wsync` `g_spot_asked` (`1357`) leaks across loaded Tribe saves; `worldobj.cpp:723-738` `game_bundle` ignores partial food-bundle amount changes.

## Root cause
- Missing `kWorldChange` / timeout cleanups, `rem_active >= 2` gate in `rivals::on_player_leave`, absolute-value `K_SPICE_TAKEN`, and incomplete `wsync`/`worldobj` diffs.

## Fix
- Added 90 s expiration (`kLeftFoodTimeout`) and `kWorldChange` / session-end cleanup for `g_left_food` and `g_bank` in `mods/coop/own_progress.cpp` (`83de8e81`), and world-scoped `r.owed` (`owed_world`) + `kWorldChange` reset of `r.led` in `mods/coop/shared.cpp` (`83de8e81`).
- Always called `race.on_player_leave()` in `mods/coop/rivals.cpp` even when `rem_active < 2` (`c51d194c`) to prevent the 300 s Host catch-up softlock.
- Added delta-tagged `K_SPICE_TAKEN` (`kDeltaTag = 0xD1`) with immediate Guest-to-Guest apply while Host is in Editor/GA in `mods/coop/space_planets.cpp` (`d6efb74c`).
- Fixed `wsync.cpp` (`s_herd_evo` extinct bit `0x200`, `r_civ_money` Host rival wealth, `r_tcolor` Host rival tribe, `g_spot_asked` reset) and `worldobj.cpp` (Creature Rivals `herd_owner` exclusion + bidirectional `0 <-> 1` herd revert, partial `game_bundle` food amount diff) (`83de8e81`).
- Switch: `space.colony_spice_delta` (`mods/coop/space_planets.cpp`, default on).
- Verification scope: New C++ unit test in `tests/rivals_tests.cpp` (`c51d194c`: `on_player_leave` with `rem_active=1`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`; `150122` `rivals_core`, `rivals_cell`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop), out/lab/20261209-150122 (rivals_core, rivals_cell).

## History
- 2026-12-09: opened from Cluster C/D audits and YouTube VOD `-xqGYWL9n-Q` verification.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
