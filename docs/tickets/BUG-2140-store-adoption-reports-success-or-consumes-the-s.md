---
id: BUG-2140
title: Store adoption reports success or consumes the source when persistence fails
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-adopt
commits: b6f1ea77
tests: tests/store_tests.cpp
switch: none (transactional store adoption commit/rollback invariant; no runtime disable switch)
signature:
docs:
related: BUG-1149, BUG-1500, BUG-2115
---

## Report
When the encoded store grows past 8 MiB during coop.store adopt, the ordinary path reports success although the
on-disk owner stays unchanged. The legacy Rivals path does report failure but consumes the source in memory,
blocking a direct retry.

## Root cause
mods/coop/store.cpp:526-548 mutates the live records and feature state before committing. Ordinary adoption
ignores the return of write_now(true) and increments g_adopted even if StoreHost::prepare_write immediately
rejects the new snapshot. Legacy adoption checks the synchronous write but has already moved the source. A
failed save leaves incompatible views of ownership until another save or reload.

## Fix
Separated `coop.store adopt` into four explicit stages across `mods/coop/store.h` and `mods/coop/store.cpp`:
- **Stage 1 (`discover_adopt_candidate`)**: Validates host/open slot (`g_host.matches_open`), unique online target,
  key availability, and ordinary vs legacy Rivals candidates while restoring `g_host.cur` after probing
  `rivals.state` so ambiguous or rejected discovery leaves zero mutations in memory.
- **Stage 2 (`stage_adopt_snapshot`)**: Builds the candidate post-adoption `pstore::Store` against a rollback
  baseline without invoking any live `Feature::adopt` callback, role change, or broadcast. Legacy handoffs stage
  `rivals::PersistedWorld::adopt_key` on a local copy and update `rivals.owner` markers; ordinary adoption runs
  staged collection inside a `CollectScope` protecting source/target/connected players, merges records via
  `Store::adopt`, rekeys built-in world claims (`rivals.state`, `tribe.owners`, `civ.owners`), and invokes optional
  `Feature::stage_adopt` hooks.
- **Stage 3 (`persist_adopt_snapshot`)**: Persists both ordinary and legacy staged snapshots synchronously via
  `write_now(true, true)`. Also tightened `write_now` so `file_of` unavailability and `WritePrep::NotOpen` return
  `false`. Any write refusal (`TooLarge`, `CollectionFailed`, profile lookup failure) or late disk commit failure
  rolls `g_host.cur` back to the baseline and returns `1` with zero feature mutations and a retryable source.
- **Stage 4 (`publish_adopt`)**: Runs only after synchronous persistence succeeds, invoking feature `adopt`
  callbacks, refreshing disk only if an unstaged feature altered world records, incrementing `g_adopted`, and
  printing the success message.

## Verification
- Pre-fix FAIL (`114e7254`, ASan+UBSan):
  - `tests/store_tests.cpp` (`test_adoption_atomic_commit_and_retry_bug2140`): 53+ failures before map lookup
    abort (ambiguous discovery polluted `g_host.cur` with `rivals.state`; ordinary 8 MiB write refusal returned 0,
    printed `"are NewPlayer's now"`, incremented `g_adopted`, mutated live role owner, and consumed source so retry
    failed; legacy 8 MiB and late commit failures consumed `name:A` in `saved` and `live.history`, blocking retry;
    ordinary late commit failure and profile/collection refusals returned 0 and mutated live state).
- Post-fix PASS (`b6f1ea77`, ASan+UBSan): `store_tests: all passed` and `tribe_rivals_tests: all passed`, covering
  ambiguous keys (duplicate ordinary names, ordinary+legacy collision, duplicate online target), 8 MiB write refusal
  and repeated failed commands for both ordinary and legacy paths, late synchronous commit failure on small ordinary
  and legacy stores, profile lookup and collection refusals, single-retry commit and reload persistence across
  restart, post-success duplicate rejection, and healthy small-store controls.
- Build and static checks: `make -j$(nproc)` (0 warnings under `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS),
  `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (PASS: absent).
- switch: none (transactional store adoption commit/rollback invariant; no runtime disable switch)
- no-fail-run: live Wine lab controls (`tribe_owners_adopt`, `rivals_tribe`) pending; pre-fix FAIL and post-fix
  PASS proved via native ASan+UBSan unit tests exercising production `store.cpp` `adopt_command` and
  `pstore::StoreHost`.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
- 2026-12-30: Fixed in b6f1ea77 on fix/l5b-adopt; verified pre-fix FAIL -> post-fix PASS in
  `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
