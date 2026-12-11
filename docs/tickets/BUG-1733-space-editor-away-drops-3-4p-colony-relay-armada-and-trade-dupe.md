---
id: BUG-1733
title: "Space Away, 3-4p Relay & Trade: tick_pending delivered item dupe, diplomacy g_ops_in Editor stall, shared colony Editor wipe, Armada delegation race/stall, CMD_SPACE_BUILD relay & empire rename"
status: fixed
kind: bug
stage: Space
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, space_null_empire, rivals_space, space_rivals_rejoin_jump
switch:
signature:
docs:
related: BUG-0542, BUG-1647, BUG-1667, BUG-1672, BUG-1681
---

## Report
Six verified Space Host-in-Editor, 3-4p relay, contract delegation, and trade duplication bugs:
1. **[HIGH - 100% ITEM/SPICE DUPLICATION ON PARTNER DISCONNECT] `mods/coop/space_trade.cpp:1857-1864` (`SP-A06`):** Unlike `on_session_end()` (`line 1911`, `BUG-0542`), `tick_pending()` refunds outbound `K_TOOL`/`K_SELL` offers on `!partner_here(to)` WITHOUT checking `!g_out[i].delivered`, deterministically duplicating Planet Busters/purple spice whenever the receiver disconnects after delivery before `K_ACK`.
2. **[HIGH - `g_ops_in` STALLS FOREVER AFTER EDITOR VISIT] `mods/coop/space_diplomacy.cpp:1083-1098, 1130-1135, 1375-1376` (`SP-A10`):** `K_STAR_OWNER`, `K_TRADE_ROUTE`, and `K_HIRED_RAID` queue into `g_ops_in` (leaving `g_in` empty). While in an Editor, `inbox_task()` preserves `g_ops_in` but only sets `g_kept_away` if `!g_in.empty()`, and `tick()` only schedules replay if `g_kept_away && !g_in.empty()`. All queued star transfers, trade routes, and hired raids stall permanently on return to Space.
3. **[HIGH - SHARED COLONY EDITS WIPED WHEN HOST IN EDITOR & GUEST 2 FIRST-SIGHTING SKIP] `mods/coop/space_map.cpp:585-588, 1999-2008, 2044-2047` (`SP-A11`):** `flush_shared_cities()` clears `g_pending_shared_apply` on `!in_space()`, destroying Guest 1's colony edits whenever Host is in an Editor and never relaying them to Guest 2. `g_pending_shared_apply` also lacks `world_epoch` tagging, and Guest 2 (`2045`) skips persistence when `prev == g_host_shared_layout_hash.end()`.
4. **[HIGH - GUEST ARMADA DELEGATION `cid=0/wave=0`, 180s STALL & `g_seen` LEAK] `mods/coop/space_contracts.cpp:1006-1044, 1485-1501` (`SP-A13`):** On `K_ARMADA_WAVE` op=1 leave race (`line 1486`), `guest_armada_send_progress(0, 3)` runs BEFORE `g_guest_wave_cid`/`g_guest_wave_num` are set (sending `cid=0, wave=0`, dropped by Host). If `start_raid()` returns `false` (`line 1489`), Guest sends nothing and stalls Host for 180s. `guest_armada_tick` uses `skg::readable` instead of `game::object_alive` and never prunes dead UFOs from `g_seen`.
5. **[HIGH - `CMD_SPACE_BUILD` DROPS GUEST1->GUEST2 RELAY WHEN HOST IS AWAY] `mods/coop/civ.cpp:4200-4221` (`C7-1`):** When Guest 1 and Guest 2 share a planet in Space Together while Host is elsewhere, `host_space_build` holds `sb` in `g_space_held` and returns at `line 4212` without calling `space_send(sb, from)` to relay to Guest 2.
6. **[MEDIUM - SPACE TOGETHER EMPIRE RENAME ONE-WAY HOST->GUEST] `mods/coop/civ.cpp:4334-4350, 5113-5123` (`C7-2`):** Only Host polls `cEmpire+0x3C` and only Guests apply `kCmdNameAnthem` sub 2; Guest empire renames never sync to Host/other Guests and get overwritten.

## Root cause
Missing `!o.delivered` guard in `tick_pending`, incomplete away-queue wakeup/persistence conditions in Editor visits, premature return before Guest-to-Guest relay, and missing error/cid handling in `BUG-1647` Armada delegation.

## Fix
- Guard `space_trade.cpp:1860` refund with `if (!g_out[i].delivered || g_out[i].kind == K_OFFER)`.
- Check `!g_in.empty() || !g_ops_in.empty()` in `space_diplomacy.cpp:1087` and `1375`.
- Tag `g_pending_shared_apply` with `world_epoch`, clear only on epoch change or session end (not `!in_space()`), relay validated blobs promptly to other Guests, and persist first-sighting shared colony layouts on Guest 2.
- Pass explicit `(cid, wave)` to `guest_armada_send_progress`, report `status = 3` when `start_raid()` fails, and use `game::object_alive` + prune `g_seen` in `guest_armada_tick`.
- Relay `space_send(sb, from)` in `host_space_build` when Host is away (avoiding double-relay on drain), and make `kCmdNameAnthem` sub 2 bidirectional in Space Together.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Unit tests in `tests/space_tests.cpp` and `tests/civ_tests.cpp`.
- Live SPORE-lab `space`, `space_editor_colonies`, and `space_contracts` runs.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
