---
id: BUG-2133
title: Space: a late restore reply leaves subsequent colony progress blocked
status: fixed
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-map
commits: 4cabca2f
tests: tests/space_tests.cpp (Space kept restore late reply & recovery after retry expiry (BUG-2133))
signature:
docs:
related: BUG-1578, BUG-2124, BUG-2125
---

## Report
The guest can finish restoring a planet after the host stops retrying. The host then preserves the old list but refuses later valid progress from this guest within the same restore scope.

## Root cause
After six retries the host sets timed_out and clears active (space_logic.h:3165). The reply matcher requires active (3190). Protection still applies (3069), so kept_roster and layout admission stay blocked (space_map.cpp:1025,2354). The late reply is deliberately ignored by the current unit test in tests/space_tests.cpp:4235. The gap is recovery after that point.

## Fix
Separated automatic retry expiry from transfer abandonment in `HostKeptTransfer` (`mods/coop/space_logic.h`). When `tick_retries()` reaches `kMaxRetries` (6), it sets `timed_out = true` and `timed_out_at = now` to stop automatic 10 s resends while keeping `active = true` and roster protection enabled. An exact late tagged `K_KEPT_DONE` (matching peer, session_gen, epoch, slot_key, transfer_id, batch_index, total_batches, and valid batch-scoped failures) or strict in-scope untagged reply for legacy `<= 1.13` single-batch transfers still advances to the next batch (with a fresh retry budget) or completes and unlocks subsequent colony/layout progress, while wrong tags, untagged/tagged mismatches, stale batches, wrong epochs/slots, and disconnected/reconnected connections remain rejected. Added `HostKeptTransfer::resync_timed_out()` and wired `try_resync_kept()` in `mods/coop/space_map.cpp` on `K_ROSTER_REQ` (immediate protected resync) and `kept_roster()` (cooldown-throttled protected probe or fresh transfer on in-session `share_serial` reload) so both tagged and untagged peers can recover without dropping host roster protection.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/space_tests.cpp`) exercising production `HostKeptTransfer`, `GuestRestoreState`, `spacekept::KeptStore`, `ColonyLayoutCache`, and `stage_commit_space_colonies` + `pstore::Store` reload; live Wine lab (`space_kept_key`, `space_colony_rejoin`) queued for integration pass.
switch: space.keep_colonies (existing BUG-0195 switch governs kept-colony restore; no new switch needed)
- Pre-fix FAIL (`tests/space_tests.cpp` under ASan+UBSan before `4cabca2f`): `space_tests: 20 FAILED` reproducing rejected exact late replies at 70.7 s and 90.9 s (tagged), 70.7 s (untagged), and multi-batch retry expiry, leaving roster/layout admission locked at 1/1 instead of persisting 2/2.
- Post-fix PASS (`4cabca2f`, ASan+UBSan `build/host/asan-ubsan/space_tests` and `space_rivals_tests`): `space_tests: all passed` and `space_rivals_tests: 801 passed, 0 failed`, confirming readiness across retry expiry (60.6 s control, 70.7 s, and 90.9 s tagged; 70.7 s untagged; 201-planet multi-batch expiry on both batch 0 and batch 1) recovers and persists subsequent planet + layout progress (2/2) across two save/reloads; wrong tag, untagged/tagged mismatch, stale batch 0 after advancing to batch 1, wrong epoch/slot, and old-connection replies after disconnect/reconnect all remain rejected; explicit `resync_timed_out()` recovers both tagged and untagged links while enforcing cooldown and never dropping protection.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp`, `python3 tools/refactor_oracle.py --verify`, `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, and `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed on `fix/l5a-map` (`4cabca2f`) and verified with ASan+UBSan `space_tests`, `space_rivals_tests`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
