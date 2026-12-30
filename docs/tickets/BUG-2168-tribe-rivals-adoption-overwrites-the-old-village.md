---
id: BUG-2168
title: Tribe Rivals adoption overwrites the old village with the temporary assignment
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-adopt
commits: ead757ee
tests: tests/tribe_rivals_tests.cpp
switch: none (canonical village adoption conflict resolution and temporary target withholding invariant; no runtime disable switch)
signature:
docs:
related: BUG-1500, BUG-1548, BUG-1580, BUG-2140, BUG-2150
---

## Report
In Tribe Rivals a returning guest with a changed identity first receives a new village. Using coop.store adopt to recover the old identity then reports success and removes the old owner. The next join can still select the temporary village and the original village claim can disappear entirely, even when writing to the correct slot succeeds.

## Root cause
mods/coop/player_store.h:528-542 gives precedence to source records on adoption. For village assignments, tribe_rivals.cpp:4901-4908 renames the old claim in place without removing the target's provisional claim or replacing its active village. Both rows now have the same key. store.cpp:538-543 immediately calls collect. The Tribe save callback at tribe_rivals.cpp:4872-4898 calls record_stored_assign (4469-4483), which overwrites the first matching row with the live target's village. On reconnect the reclaim loop at 4590-4603 stops at the first eligible row.

## Fix
Resolved Tribe Rivals village conflicts before collection and withheld temporary live target assignments until safe rebind across `mods/coop/tribe_rivals_logic.h` and `mods/coop/tribe_rivals.cpp`:
- Added canonical helpers in `mods/coop/tribe_rivals_logic.h`: `adopt_stored_tribe_claims` (gives the source village precedence in both claim orders, deduplicates `from`/`to` to exactly one claim, and preserves the target's claim when the source had no village), `find_eligible_persisted_tribe`, `decode_stored_tribe_claims`, and `encode_stored_tribe_claims`.
- Wired `store_stage_adopt` into `store::add({"tribe.rivals", ...})` so `coop.store adopt` stages the conflict-resolved `tribe.rivals` record and `tribe.rivals.owner` markers before synchronous persistence without mutating live state (preserving the original owner if persistence fails).
- Updated `store_adopt` to apply `adopt_stored_tribe_claims` and mark `g_adopt_rebind_pending[p]` for any live target slot still holding a different temporary village.
- Updated `store_save`, `preserve_leaving_guest_village` (disconnect / slot-reuse), and `host_ensure_assignments` to withhold temporary villages and temporary live relations/pets while `g_adopt_rebind_pending[p]` is active, and added `try_rebind_adopted_village` (with `stash_left_species_slot`) to rebind cleanly onto the original village as soon as it is eligible without stealing a third site.
- Deduplicated matching keys in `record_stored_assign`.

## Verification
- Pre-fix FAIL (`30e24f83` + test slice, ASan+UBSan):
  - `tests/tribe_rivals_tests.cpp` (`test_tribe_rivals_adoption_preserves_source_village_bug2168`): `35 FAILED` against the unfixed production `store_save`/`store_adopt`/`preserve_leaving_guest_village` callbacks with real `store.cpp` `adopt_command`. Both claim orders (source-first and target-first) with live temporary village 222 produced duplicate claims, overwrote 111 with 222 across repeated saves, clobbered adopted NPC relations on disconnect before rebind, and reclaimed 222 instead of 111 on reload/rejoin; target-first inactive claims also selected 222.
- Post-fix PASS (`ead757ee`, ASan+UBSan): `tribe_rivals_tests: all passed` and `store_tests: all passed`, covering both claim orders with temporary village 222 live, 3 repeated saves before rebind, disconnect before rebind + reload + reclaim verifying original village 111, 4 buildings, 264 food, tier 2, adopted relations, single claim, and unreserved 222; live rebind while connected (both blocked while 111 is unavailable without stealing third site 333, and immediate transfer once 111 becomes eligible); persistence failure preserving original owner `src -> 111` and single-write retry; inactive target controls in both orders; source-without-village control preserving target 222; unrelated player `other -> 333` preservation; and 4-field fallback compatibility without `stage_adopt`.
- Build and static checks: `make -j$(nproc)` (0 warnings under `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS), `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (PASS: absent).
- switch: none (canonical village adoption conflict resolution and temporary target withholding invariant; no runtime disable switch)
- no-fail-run: live Wine lab controls (`tribe_owners_adopt`, `rivals_tribe`) pending; pre-fix FAIL and post-fix PASS proved via native ASan+UBSan unit test exercising production `store.cpp` `adopt_command`, `tribe_rivals.cpp` persistence/rebind/leave callbacks, and `tribe_rivals_logic.h`.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
- 2026-12-30: Fixed in ead757ee on fix/l5b-adopt; verified pre-fix FAIL -> post-fix PASS in `tests/tribe_rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
