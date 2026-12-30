---
id: BUG-2213
title: Out-of-order guest poses change pack stance and reset Space emigration before rejection
status: fixed
kind: desync
stage: Creature, Space
reported: 2026-12-29
source: code review
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-pose
commits: 66a11e8d
tests: tests/validate_tests.cpp (test_bug2213_pose_acceptance_order)
signature:
docs:
related: BUG-0053, BUG-1770, BUG-2151
---

## Report
With the same guest continuously connected, deliver a movement snapshot
followed by an older one. The host can switch the guest's pack into sprint
until a later correction, even though the accepted state says standing.
In Space Rivals, a delayed menu pose can mark a completed emigration as
pending and trigger an unnecessary assignment resend.

## Root cause
mods/coop/net/session.cpp:712-719,1082-1089 records the latest timestamp but
still invokes the state callback for a reordered snapshot. In session_glue.cpp:
2115-2143 the host calls the menu and NPC handlers before SnapshotBuffer::push
rejects older states (net/interp.h:375-396). In contrast, HP and Civ use the
acceptance check after insertion. See npc.cpp:1814-1828 for stance changes
and space_rivals.cpp:279-285,1314-1316 for resetting and resending assignments.
This does not require slot replacement or a new connection.

## Fix
Extracted `coop_core::apply_player_state` in `mods/coop/session_glue.cpp` and routed `handle_player_state` through
it so `SnapshotBuffer::push` runs first and ALL pose-derived side effects (`spacerivals::on_peer_menu_or_share`,
`npc::on_player_state`, `revive::note_player_state`, `civ_rivals::on_peer_world_exit`, and guest
`observe_dna_host_world`) execute strictly when the incoming `PlayerState` is accepted by the buffer.
Added `test_bug2213_pose_acceptance_order` in `tests/validate_tests.cpp` covering older and duplicate Creature
sprint/sneak poses, older and duplicate Space menu poses, fresh transitions, 32-bit sender timestamp wrap
(`0xFFFFFF9C` -> `0x00000064`, delayed `0xFFFFFFCE`), `time_ms == 0` first/duplicate poses, Civ exit, and guest
host-world observation.

## Verification
- Pre-fix FAIL (`test_bug2213_pose_acceptance_order` under ASan+UBSan): 13 FAILED assertions confirming rejected
  older/duplicate Creature poses mutated pack stance, rejected Space menu poses cleared `emig_applied`, delayed
  pre-wrap poses mutated stance/emigration, and rejected host poses re-ran `host_world_obs`.
- Post-fix PASS (`66a11e8d`): `validate_tests` and `dna_tests` pass cleanly under ASan+UBSan with zero compiler
  warnings; `make -j$(nproc)` cross-compiles cleanly (`-Werror`); `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`,
  and `dep_cycles.py` (`net_out_edges=0`) all pass.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in 66a11e8d on fix/l4-pose; verified under ASan+UBSan (`validate_tests`, `dna_tests`) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
