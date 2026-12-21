---
id: BUG-1654
title: "Core & Lobby: foreign creations library stalls Guest 1 -> Guest 2 when Host has foreign=off, and F9 Jump lacks 3-4p target picker"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of mods/coop/creations_library.cpp, coop.cpp, coop_ui.cpp, spacecoop.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: c51d194c, 2e1e876c, bcf3f675, f9f4b22c
tests: shared_library, space_coop, rivals_designs_jump, tests/library_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-0072, BUG-0075
---

## Report
1. **Shared Creations Library foreign-creation sync stalls Guest 1 -> Guest 2 when Host has `foreign=off` (default):** Guest 2 (with `foreign=on`) receives Host's creations, but Guest 1's foreign creations are announced to Guest 2 and then never arrive.
2. **F9 Lobby UI "Jump to" button (`D.jump_btn`) lacks a 3-4 player target selector:** Unlike `D.give_btn` (which pairs with `D.give_next` `>` to cycle target players), `D.jump_btn` hardcodes `0xFF` (first eligible peer), preventing players in 3-4p Space sessions from choosing which partner to jump to via the F9 Lobby button.

## Root cause
1. `mods/coop/creations_library.cpp:881-979` (`library_message`): Host relays Guest 1's `kListHave` verbatim to Guest 2 even when Host has `g_allow_foreign == false`, parks Guest 2's `kListWant(h)` in `g_pending_wants[h]` without forwarding `kListWant(h)` to Guest 1 (`g_peer_have[1]`), and rejects incoming `kKindLibPng` at line 942 before reaching the `g_pending_wants` relay block at lines 952-962.
2. `mods/coop/coop.cpp:2382, 2417-2427` and `coop_ui.cpp:2048-2073`: `D.jump_btn` ignores `give_target()` and calls `spacecoop::jump(0xFF)` unconditionally.

## Fix
- Fixed pass-through foreign creation relay in `mods/coop/creations_library.cpp` (`library_message()`, `g_relay_asked`): when Host has `foreign=off`, Host forwards Guest 2's `kListWant` to the holding Guest (`g_peer_have`) and relays the incoming `kKindLibPng` to `g_pending_wants` without adopting/storing it on Host.
- Wired F9 Lobby "Jump to" button (`D.jump_btn`) in `mods/coop/coop.cpp` (`init_ui()`) and `mods/coop/coop_ui.cpp` (`refresh_lobby()`) to use `give_target()` and show the `>` target selector in 3-4p Space even when cargo spice is 0.
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`; `144554` `shared_library`; `145728` `rivals_designs_jump`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop), out/lab/20261209-144554 (shared_library), out/lab/20261209-145728 (rivals_designs_jump).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Core & Lobby audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
