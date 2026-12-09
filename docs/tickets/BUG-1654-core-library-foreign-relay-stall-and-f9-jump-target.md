---
id: BUG-1654
title: "Core & Lobby: foreign creations library stalls Guest 1 -> Guest 2 when Host has foreign=off, and F9 Jump lacks 3-4p target picker"
status: open
kind: bug
stage: All
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of mods/coop/creations_library.cpp, coop.cpp, coop_ui.cpp, spacecoop.cpp
role: guest
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Core & Lobby audits.
