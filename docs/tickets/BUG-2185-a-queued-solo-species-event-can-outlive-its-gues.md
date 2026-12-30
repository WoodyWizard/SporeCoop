---
id: BUG-2185
title: A queued solo species event can outlive its guest slot in Creature Rivals
status: fixed
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-social
commits: f88a975e
tests: tests/social_tests.cpp (test_bug2185_pending_solo_slot_reuse), tests/creature_rivals_tests.cpp
signature:
docs:
related: BUG-0422, BUG-1527, BUG-2016
---

## Report
In Creature Rivals, a guest impresses a wild creature while the host is away.
On return the host accepts the guest's species event and queues its application
outside the frame. If the guest leaves before the callback, the event survives
and can modify a cleared or reassigned slot's species record.

## Root cause
mods/coop/social.cpp:3697-3737 queues a PendingSoloEntry with a numeric sender,
world and session/world generation. The social.games leave hook at 1989-2011
cleans g_pending and the solo deduplication set but skips g_pending_solo in both
forget and held. The deferred callback at 3659-3680 checks the world and generation
but accepts a now empty slot via host_world.h:187-190. A same-world replacement
also passes. The Rivals event handler at creature_rivals.cpp:2751-2800 uses
the slot to select the species table. Session glue calls forget_all on both
leave and join at session_glue.cpp:2090,1472.

## Fix
Added per-slot participant incarnation tracking (`social_logic::SlotTable`) and the portable pending solo queue (`social_logic::SoloPendingQueue`) in `mods/coop/social_logic.h`, wired into `mods/coop/social.cpp`.

- Updated `PLAYER_STATE("social.games", ...)` to retire pending solo entries for the departing player and include them in `held(id)`.
- Registered `LIFECYCLE_HOOK("social.player", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, -55, ...)` to retire pending solo entries and advance/clear the slot's `SlotToken` (`gen` + `lifecycle::Ctx::join_serial`).
- Switched `host_solo()` deferred dispatch to `sk_post_outside_frame` and validated each detached entry with `SoloPendingQueue::entry_valid()` against `defer_gen`, `cur_world`, `!peer_elsewhere`, and `g_slots.matches(from, owner)` before applying to Rivals or Together species tables.
- Cleared `g_solo_pending` on both world and session teardown (`LIFECYCLE_STATE("social.solo")` and `reset_social_state()`), clearing active slot incarnations on session end while preserving monotonic generation counters.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/social_tests.cpp`, `tests/creature_rivals_tests.cpp`); live lab rapid leave-and-replacement check queued for integration pass.
switch: social.solo_table (existing BUG-1527 switch; slot-incarnation retirement and validation are unconditional invariants)
- Pre-fix FAIL (ASan+UBSan): both `social_tests` (`Assertion 'q.held_for(1) == 1u' failed`, exit 134) and `creature_rivals_tests` (`Assertion 'q.held_for(1) == 1u' failed`, exit 134) reproduced the unreported/unretired pending solo queue entry.
- Post-fix PASS (`f88a975e`, ASan+UBSan): `social_tests: OK` and `creature_rivals_tests: all passed`, verifying slot reuse before drain and after detachment (zero credit to empty slot or replacement B in `PerPlayerSpeciesTables::record_impress`), survival of another player's simultaneous events, and world and session teardown invalidation.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py` (0 problems), `re_lint.py` (0 problems), `docs_lint.py` (0 problems), `labimpact.py --check`, `msg_manifest.py check`, `refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `f88a975e` on `fix/l5b-social` and verified with ASan+UBSan `social_tests`, `creature_rivals_tests`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
