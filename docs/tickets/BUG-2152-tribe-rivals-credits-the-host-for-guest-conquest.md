---
id: BUG-2152
title: Tribe Rivals credits the host for guest conquests after a session restart
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l7-claim
commits: e216258e
tests: tests/tribe_rivals_tests.cpp
switch: none (world persistence of conquest ownership, Chronicle NPC award deduplication, and conservative unowned ruin scan invariant; no runtime disable switch)
signature:
docs:
related: BUG-1548, BUG-1580, BUG-1776, BUG-1811
---

## Report
Rehost Tribe Rivals on the same planet after a guest conquers NPC villages. If the villages still carry their conquered flags, the host receives credit for all of them. The change can turn an unfinished race into a host victory.

## Root cause
The live conquest path records the actor in g_npc_rels (mods/coop/tribe_rivals.cpp:1743-1760). The session end hook at 5463-5473 runs reset_runtime, clearing both g_chronicle_npc_awarded and g_npc_rels (5410, 5431), including offline ownership. Rehosting ends the old session before starting a new one (session_glue.cpp:2272-2286).

The Tribe store callbacks at 4835-4899 restore village assignments and starter tools, but omit the conqueror of each NPC. In host_eval_tick at 4733-4737 every unclaimed conquered flag is assigned to player 0, even if the guest has reclaimed the correct village. This requests Chronicle points again and affects the majority decision at 4793-4794 and 4828-4830.

## Fix
Persisted Tribe Rivals conquest ownership and issued Chronicle NPC award identities with the world store and added conservative legacy-ruin handling across `mods/coop/tribe_rivals_logic.h` and `mods/coop/tribe_rivals.cpp`:
- Added bounded v1 world record `"tribe.rivals.progress"` (`encode_stored_tribe_progress`, `decode_stored_tribe_progress`, `collect_stored_tribe_progress`, `restore_stored_tribe_progress`, `adopt_stored_tribe_progress`) alongside existing `"tribe.rivals"` v2 village claims, preserving full compatibility with legacy v1/v2 saves and unknown future record versions.
- Extended `NpcRelations` with `unowned_conquered`, `mark_offline_conquered`, `mark_unowned_conquered`, and non-destructive merge semantics in `restore_player` / `adopt_key`.
- Updated `store_load_if_opened` to restore host conquests into `per_player[0]`, offline guest conquests into `offline_by_key` (or directly into an already-bound live guest slot), and all claimed `(player_key, npc_pol)` Chronicle awards into `g_chronicle_npc_awarded` before `host_eval_tick` evaluates progress, while preserving in-memory live conquests across first-save `opened_by_save()` and clearing stale state on real world changes.
- Updated `store_save`, `store_stage_adopt`, and `store_adopt` to persist and atomically migrate both `"tribe.rivals"` and `"tribe.rivals.progress"`, union non-host owner keys into `"tribe.rivals.owner"` markers (including conquest-only players), withhold temporary live slots while `g_adopt_rebind_pending` is set, and immediately merge adopted offline conquests for connected targets without pending village rebinds.
- Added `classify_conquered_npc_scan` / `scan_npc_conquered_state` in `host_eval_tick`: pre-existing conquered ruins with no persisted conqueror (legacy saves) are marked `unowned_conquered` on the initial scan without crediting host 0 or issuing Chronicle rewards, stale restored conquests are dropped if the loaded world has `!tribe_conquered`, and live living-to-conquered transitions still fall back cleanly to host attribution. Also restored offline relations for already-present guests at the top of `host_eval_tick` before scanning progress.

## Verification
- Pre-fix FAIL (`0c819455` + test slice, ASan+UBSan):
  - `tests/tribe_rivals_tests.cpp` (`test_tribe_rivals_conquest_restart_and_adoption_bug2152`): `28 FAILED` against unmodified production `store_save`/`store_load_if_opened`/`store_stage_adopt`/`store_adopt`. Session restart cleared all conquest ownership and Chronicle NPC awards (host=0/guest=0 offline before scan, losing all 3 conquests and 4 Chronicle award keys across restart, adoption, and first-save persistence).
- Post-fix PASS (`e216258e`, ASan+UBSan): `tribe_rivals_tests: all passed` and `store_tests: all passed`, verifying:
  - 1 host conquest + 2 guest conquests out of 5 NPCs (threshold 3): before restart, guest-only reconnect, restart with guest offline (host=1, guest=0 offline, free=2, winner=255, 0 bonus Chronicle points), guest rejoin reclaiming village 400 (host=1, guest=2, free=2, winner=255, 0 bonus Chronicle points), and second save/restart.
  - Reverted world control (`dead=0`): clears stale restored conquests (0 vs 0, free=5, 0 bonus points).
  - Adoption (`coop.store adopt NewPlayer OldPlayer`) with write-failure rollback + atomic retry, conquest-only owner adoption without a village claim, and immediate live-target merge across restart.
  - Legacy v1 and v2 `"tribe.rivals"` saves without `"tribe.rivals.progress"`: decode village claims cleanly, mark pre-existing ruins as unowned on initial scan (host=0, guest=0, 0 Chronicle points, free=2), and credit a subsequent living-to-conquered transition once.
  - First-save `opened_by_save()` retention of live conquests, plus malformed/truncated decode rejection and unknown future-version preservation.
- Build and static checks: `make -j$(nproc)` (0 warnings under `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS), `python3 tools/tickets.py check` (0 problems).
- switch: none (world persistence of conquest ownership, Chronicle NPC award deduplication, and conservative unowned ruin scan invariant; no runtime disable switch)
- no-fail-run: live Wine lab controls (`tribe_conquest_guest`, `tribe_away_conquest`, `rivals_tribe`) pending; pre-fix FAIL and post-fix PASS proved via native ASan+UBSan unit tests exercising production `store.cpp` `adopt_command`, `tribe_rivals.cpp` store/scan callbacks, and `tribe_rivals_logic.h`.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
- 2026-12-30: Fixed in e216258e on fix/l7-claim; verified pre-fix FAIL -> post-fix PASS in `tests/tribe_rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
