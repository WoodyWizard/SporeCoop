---
id: BUG-1689
title: "Civ: ghost full-HP destroyed turrets on Guests (turret HP/ruin state unsynced), Guest vehicles ignore direct right-click attack/capture orders from idle, and missing capture progress/beams"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 02:50:36, 03:10:57, 03:12:12, 03:26:20, 03:41:51, 03:50:50) + SporeApp.exe 0x00BD0660 / 0x00CAC1A0 disassembly
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: fe447ca2, ef65d895
tests: civ_coop, civ_build_refund, rivals_civ, tests/civ_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1639, BUG-1640, BUG-1663, BUG-1690
---

## Report
Three major Civilization Guest combat & control bugs confirmed on YouTube VOD `-xqGYWL9n-Q` and verified still open on `main` (`0.8.6`):
1. **Ghost full-HP destroyed turrets on Guests (`03:10:57`, `03:25:03`, `03:50:50`):** Disassembly of `cTurret::TakeDamage` (`0x00BD0AC9..0x00BD0B10`) proves that in Civ Stage, dead turrets (`comb+0x34 == 2`) are NOT removed from `city+0x354` (`mTurrets`), only switched to a ruin state. `civ.cpp:2684-2717` (`kTurretChunk`) sends ONLY `(x, y, z)` with ZERO HP or ruin-state data, `civ_guest.cpp:131-193` (`guest_building_hp`) ignores `city+0x354`, and `civ_shots.cpp:727` (`cosmetic_hit`) drops local turret damage on Guests. Every damaged/destroyed turret remains full-HP and standing on Guests!
2. **Guest vehicles ignore direct right-click attack/capture orders from idle (`03:38:28`, `03:41:51`, `03:46:08`):**
   - `cVehicle::SetOrder` (`0x00CAC1A0..0x00CAC1BB`) returns early without waking BT (`0x00C9F950`) if `current.target == target && current.type == type` on a stale unpopped Host order; clicking ground first (`CMD_MOVE` -> `0x00CAAAA0`) clears the queue so the next `CMD_ORDER` works!
   - Clicking a building/turret/city hall sends `encode_target` `kind = 3` (`noun + pos`) (`civ.cpp:532-541`), which fails Host's `10.f` m lookup (`civ_host.cpp:1250`) whenever slots shift or collapse.
   - `civ_host.cpp:1490` hardcodes `OrderStamp(v, 0)` instead of forwarding the order flag.
3. **Missing capture progress bars & attack/capture/preach beams on Guests (`02:50:36`, `03:12:31`):** `civ_shots.cpp:258-262` drops `tkind == 2` shots (including religious/capture beams), geyser capture beams are unhooked, and non-military capture bars (`+0x750`/`+0x758`) fail to update with skipped vehicle BT.

## Root cause
- Missing turret `hp` & `state` replication in `kTurretChunk`/`guest_building_hp`; `SetOrder` early-return & `encode_target` building-to-city fallback; `civ_shots.cpp` dropping `tkind == 2` beams.

## Fix
- Added backward-compatible turret HP and ruin-state (`t+0x588+0x34 == 2`) tail to `kTurretChunk` in `mods/coop/civ.cpp` (`host_send_turrets()`, `guest_turrets()`), reconciling destroyed/repaired turrets immediately on Guests.
- Cleared stale vehicle order queues via `SporeCoop::Vehicle_ClearOrders` (`0x00CAAAA0`) before `o_SetOrder` in `host_command()` and added building/hall/turret fallback matching in `resolve_target()` (`mods/coop/civ_host.cpp`).
- Fixed `cCity` spatial target offset (`city + 0x120`) for `tkind == 2` preach/capture beams in `mods/coop/civ_shots.cpp` (`fire_observed()`, `guest_fire()`), sped up active conversion/buy sync to 0.35 s, and updated `+0x750` conversion meter directly in `mods/coop/civ_influence.cpp`.
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `civ_coop`; `144554` `civ_build_refund`; `145728` `rivals_civ`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (civ_coop), out/lab/20261209-144554 (civ_build_refund), out/lab/20261209-145728 (rivals_civ).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and `SporeApp.exe` disassembly.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
