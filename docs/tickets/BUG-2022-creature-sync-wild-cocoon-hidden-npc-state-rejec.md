---
id: BUG-2022
title: Creature: sync wild cocoon/hidden NPC state, reject damage to cocooned NPCs, clear host g_known on editor return and speed up view-centre refresh
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 0be70679
tests: tests/npc_tests.cpp, pack_editor_cap, rivals_creature
switch: none (wild cocoon state sync and damage guard)
signature:
docs:
related:
---

## Report
During Creature Stage co-op, Guests saw wild nests that were cocooned/hidden on Host as visible passive creatures and could kill them for free 30 DNA. After Host exited the Creature Editor, Guests also saw empty or invisible wild nests until a delayed `MSG_NPC_RESYNC` arrived, and fast-moving Guests waited up to 5 seconds before nearby nests streamed in.

## Root cause
1. `npc.cpp` did not transmit wild NPC hidden/cocoon state (`+0x135 == 0` or `+0xB58 & 0x800`), and `guest_tick()` unconditionally forced live proxies visible (`+0x135 = 1`, `&= ~0x800`, `alpha = 1.0f`). On Host, `MSG_DAMAGE_REQ` accepted Guest hits against cocooned wild NPCs.
2. When Host returned from the Creature Editor, `g_known[guest]` still held stale NPC IDs from before away-play, delaying `MSG_NPC_SPAWN` until Guests requested resync.
3. `view_centres.cpp` relied on native `Relevance_Update`'s fixed 5-second accumulator (`0x167A490`), leaving nests near fast-moving Guests unpopulated for several seconds.

## Fix
- Added `kNpcFlagCocoon` (`0x80`) plus pure helpers (`is_wild_cocooned`, `allow_damage_to_npc`, `proxy_should_hide_cocoon`) in `mods/coop/npc_logic.h` and unit tests in `tests/npc_tests.cpp`.
- Set `kNpcFlagCocoon` in `host_state()` and `send_spawn()` when a live wild NPC has `+0x135 == 0` or `(+0xB58 & 0x800) != 0`; mirrored the hidden/untargetable state in `guest_tick()` and restored visibility when the flag clears.
- Rejected Guest `MSG_DAMAGE_REQ` hits on Host when `allow_damage_to_npc()` returns false.
- Detected Host Editor exit in `npc.cpp` `tick_frame()` and cleared `g_known` for all Guests so `MSG_NPC_SPAWN` streams immediately.
- Triggered `Relevance_Update` early in `mods/coop/view_centres.cpp` (1.5 s interval when any Creature-stage Guest moved > 25 m since the last pass, passing `dt_ms = 6000`).

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (01:21:32-01:28:03) reproduction + host unit suite
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `npc_tests` cocoon predicates under ASan/UBSan): PASS
- Live SPORE-lab PASS: `20261222-125529` (`rivals_creature`), `20261222-130347` (`pack_editor_cap`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 0be70679; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
