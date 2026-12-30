---
id: BUG-2227
title: The first named store can discard progress collected before the first campaign save
status: fixed
kind: bug
stage: Creature
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bind
commits: 9dbac0f5
tests: tests/own_progress_tests.cpp
switch: none (provisional current-world store binding invariant; no runtime disable switch)
signature:
docs:
related: BUG-1469, BUG-1499, BUG-1875, BUG-2170
---

## Report
With individual progression, the host can have a valid Creature progress report before this campaign has a
resolvable store slot. If the first save opens the store, that progress can disappear from memory and from
the save. A later report may repair it, but a Save and Quit or an offline guest need not supply another
report.

## Root cause
mods/coop/own_progress.cpp:367-375,1077-1089 retains a report under the stage ID even without an open store.
On first binding, recs_load at 304-316 compares the empty g_recs_store_world with the first resolved name,
then clears all records. The registered opened callback at 365 runs before recs_save in store.cpp:383-408.
world.cpp:3454-3466 can return an empty slot key even with a known planet. The nearby history.cpp:270-281
explicitly distinguishes first binding from switching slots.

## Fix
Updated `mods/coop/own_progress.cpp` to track the current world generation (`g_world_gen`), last bound world
generation (`g_bound_world_gen`), and per-key provisional generation (`g_provisional_gen`) for reports and
revive debt charges recorded while `store::world()` is unresolved.
- On the first binding of an unbound world generation (via either first tick or first save), `recs_load()`
  preserves matching provisional records from `g_world_gen` and merges them with any previously saved record
  via `merge_provisional_record` (live values win over older disk values; first-bind merges preserve disk
  debt alongside new provisional debt, and debt-only charges preserve saved progress).
- On a genuine campaign switch (same-planet-name slot A -> B or stale provisional records after `kWorldChange`),
  unrelated records are discarded.
- Guarded `recs_save` to require exact store binding (`&s == store::world()`, matching `g_store_serial` and
  `g_recs_store_world`), synchronized `recs_load()` before mutations when a store is already open, and wired
  `reset_world_store_binding` / `reset_session_store_binding` into lifecycle resets.

## Verification
- Pre-fix FAIL (`96d85c11`, `tests/own_progress_tests.cpp` `first_store_binding_bug2227` under ASan+UBSan):
  5 failures: 234-DNA report before first save disappeared from both memory and parsed save (2 checks),
  234-DNA report before first tick disappeared from both memory and parsed save (2 checks), and first-bind
  merge with an existing saved record (`dna=100, debt=10`) lost the provisional 234-DNA report (1 check),
  while opening the slot first and switching A -> B controls passed.
- Post-fix PASS (`9dbac0f5`, `tests/own_progress_tests.cpp` under ASan+UBSan): `own_progress_tests: 0
  failure(s)`, covering first save binding, first tick binding, open-first control, merge with pre-existing
  disk record + offline guest + debt-only provisional charge, same-slot hold/reopen without double-charging
  debt, campaign switch A -> B isolation, obsolete provisional discard across world change, `recs_adopt`
  migration, and unbound `recs_save` refusal.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems).
- no-fail-run: live Wine lab control (`own_progress_store`) pending; pre-fix FAIL and post-fix PASS proved via
  native ASan+UBSan unit test exercising production `own_progress.cpp` callbacks and `pstore::StoreHost`.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
- 2026-12-30: Fixed in 9dbac0f5 on fix/l4-bind; verified pre-fix FAIL -> post-fix PASS in `tests/own_progress_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
