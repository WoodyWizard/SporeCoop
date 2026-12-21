---
id: BUG-1691
title: "UI & Toasts: 7 personal C.notice() calls broadcast to all players (incl. self-neutrality toast), winner sees 'Copy items from <self>', bogus 'joined the pack' on connect, duplicate outfit/war toasts, and Rivals cinematic wait toast"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 00:44:48, 01:15:48, 01:36:12, 02:09:12, 02:21:12, 03:28:36, 03:38:36) + VOD Cluster Expander 2
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 40ce8d97, 1c3a1842, f5fb69af, c51d194c, 2e1e876c
tests: rivals_core, ui_privacy_i18n, tests/rivals_tests.cpp, tests/net_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1692, BUG-1694
---

## Report
Broadcast-vs-unicast, self-target, and spurious toast cluster verified across `mods/coop/` on `main` (`0.8.6`):
1. **7 personal/local messages wrongly call global broadcast `C.notice(...)` instead of local `C.feed(...)` or unicast:**
   - `civ_rivals.cpp:2642` (VOD `03:38:36`): broadcasts `"Соперники: вы в нейтралитете с Vlaid18"` to ALL players including victim `Vlaid18` himself!
   - `civ_rivals.cpp:1643`: broadcasts local `"вы союзники с %s"` to all players.
   - `cell_rivals.cpp:263` (`"Draft copy unlocked"`), `cell_rivals.cpp:812` (`"Cell Rivals progress restored"`), `cellsync.cpp:678` (`"Revive is on cooldown"`), `creature_rivals.cpp:1899` (`"Высокоуровневое существо заменено"`), and `civ.cpp:1805` (`"this city is not in the host's game"`) all broadcast personal local events to every player.
   - `civ_rivals.cpp:1679, 2850, 3029` broadcast private ally Sporebucks gifts to enemy 3rd-party rivals, and `rivals.cpp:1331-1335, 1555-1558` broadcast personal Influence gains to enemy rivals while omitting Host.
2. **Draft winner sees `"Copy items from <self>"` (`rivals.cpp:1474-1477`, VOD `02:09:12`):** `start_draft()` formats one string and sends it to everyone including `winner`.
3. **Bogus `"joined the pack"` in Galaxy Menu and during disconnect/reconnect (`net/session.cpp:1133-1139` + `session_glue.cpp:1038-1039`, VOD `01:15:48`, `02:21:12`):** `MSG_WELCOME` invokes `cb.player_join(pl)` for every already-present peer in `roster_`, emitting Creature-stage wording `"joined the pack"` in menus/disconnects.
4. **Duplicate outfit toasts & wrong Rivals wording (`session_glue.cpp:253` + `designs.cpp:268-269`, VOD `00:44:48`):** Both fire back-to-back, and `session_glue.cpp:253` says `"everybody's tribe wears it"` even in Tribe Rivals.
5. **Duplicate diplomacy proposals/logs (`rivals_logic.h:498, 563`, `coop.cpp:197`, VOD `01:36:12`):** `ProposeAlly`/`ProposePeace` don't reject duplicate pending proposals and `chat_log` has no dedup.
6. **Together cinematic-wait toast fires in Civ/Tribe Rivals (`civ_host.cpp:593, 601`, `tribe.cpp:5754, 5770`, VOD `03:28:36`):** Missing `!civ_rivals::active()` / `!tribe_rivals::active()` guard.

## Root cause
- Subsystem `C.notice` aliases global broadcast `coop_core::notice(t, -1)`, `rivals.cpp` pre-renders single English strings over `K_EVENT`, and `session.cpp:1136` fires `player_join` on initial `MSG_WELCOME` hydration.

## Fix
- Replaced broadcast `C.notice` with local `C.feed` or pair/unicast notices for personal events across `mods/coop/civ_rivals.cpp` (`notify_pair()`), `mods/coop/civ.cpp` (`1c3a1842`), `mods/coop/cell_rivals.cpp` & `mods/coop/cellsync.cpp` (`f5fb69af`), `mods/coop/creature_rivals.cpp` (`87a24c3f`), and `mods/coop/rivals.cpp` (unicast personal Influence gains/buys, per-recipient localized `render_rivals_event()` so Draft winner never sees `"Copy items from <self>"`, `c51d194c`).
- Added `Session::in_welcome()` (`mods/coop/net/session.h` / `session.cpp`) and suppressed join toasts during `MSG_WELCOME` hydration in `mods/coop/session_glue.cpp`, deduplicated/localized Rivals-aware outfit toasts, rejected duplicate pending `ProposeAlly`/`ProposePeace` offers in `mods/coop/rivals_logic.h`, added 2.5 s `chat_log()` dedup in `mods/coop/coop.cpp` (`c51d194c`), and guarded Together cinematic-wait toasts with `!civ_rivals::active()` (`civ_host.cpp`, `1c3a1842`) / `!tribe_rivals::active()` (`tribe.cpp`, `40ce8d97`).
- Verification scope: New C++ unit tests in `tests/net_tests.cpp` (`test_welcome_hydration_flag`) and `tests/rivals_tests.cpp` (`test_v087_rivals_ui_privacy_and_ranks`) (`c51d194c`) + `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `ui_privacy_i18n`; `150122` `rivals_core`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (ui_privacy_i18n), out/lab/20261209-150122 (rivals_core).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and VOD Cluster Expander 2 audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
