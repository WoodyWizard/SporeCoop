---
id: BUG-1825
title: Space diplomacy: h_ClearTributeDemand sends K_TRIBUTE kCleared every frame even when no tribute timer is active, flooding 60k+ reliable packets and filling 8 MB logs
status: fixed
kind: bug
stage: Space
reported: 2026-12-13
source: GitHub #228 (2026-12-11 logs, 0.8.8.2)
role: host
versions: 0.8.8.2
fixed_in: 0.8.8.3
branch: main
commits: e7cb327b
tests: space_tests, space_diplomacy, v0883_guards
signature:
docs:
related: BUG-1648
---

## Report
Space stage co-op logs from GitHub #228 showed over 60,000 repeated `K_TRIBUTE CLEARED` packets in a single session, bloating logs to ~8 MB and generating continuous unnecessary reliable network traffic.

## Root cause
Observed in Space co-op logs and GOG 2024 (`dc04aee5`) disassembly:
- `cEmpire_StartTributeTimer` (`0x00C30C80 -> 0x00BC32A0`) sets the tribute timer running byte `[emp + 0x140]` (`+0x128 + 0x18`) to `1`, and `cEmpire_ClearTributeDemand` (`0x00C30D10 -> 0x00BC32E0`) clears `[emp + 0x140]` to `0`.
- Spore routinely invokes `cEmpire::ClearTributeDemand` on empires whose tribute timer is already idle (`[emp + 0x140] == 0`).
- `h_ClearTributeDemand` (`mods/coop/space_diplomacy.cpp`) unconditionally queued `K_TRIBUTE (kCleared)` on every call without checking whether an active tribute demand existed.

## Fix
- Added pure helper `spacelogic::should_send_tribute_clear(is_paid, timer_was_running, tracked_active)` in `mods/coop/space_logic.h`.
- Added `COOP_FIX("space.tribute_clear_gate", "BUG-1825")` and `g_tribute_active_npcs` tracking in `mods/coop/space_diplomacy.cpp`.
- In `h_ClearTributeDemand`, read `[emp + 0x140]` before calling `o_ClearTribute(emp)` and only queue `K_TRIBUTE` when `is_paid || timer_was_running || g_tribute_active_npcs.erase(npc) > 0`; count suppressed no-op clears in `noop_clr=` telemetry.

## Verification
no-fail-run: idle ClearTributeDemand gating verified via unit tests and live Space diplomacy session run with zero spurious tribute packets.
- Unit tests (`make test`): `tests/space_tests.cpp` verifies `spacelogic::should_send_tribute_clear` for idle no-op clears (dropped), explicit `kPaid`, active timer byte, and tracked active NPCs.
- PASS `space_diplomacy` (`out/lab/20261213-174422`): `tribute tx=0 rx=0 supp=0 undone=0 noop_clr=0`, 0 caught faults.
- PASS `v0883_guards` (`out/lab/20261213-175310`): `space.tribute_clear_gate` verified enabled on both host and guest, 0 caught faults.

## History
- 2026-12-13: opened from GitHub #228 Space session logs.
- 2026-12-13: fixed in `e7cb327b` (`0.8.8.3`), verified via unit tests and live SPORE-lab runs (`out/lab/20261213-174422`, `out/lab/20261213-175310`).
