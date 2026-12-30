---
id: BUG-2137
title: Fields: the host retains expired values for departed world objects
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bound
commits: 72981df2
tests: tests/core_tests.cpp
switch: none (bounded cache expiry pruning is byte-equivalent on the wire; verified by native pre-fix FAIL vs post-fix PASS tests)
signature:
docs:
related: BUG-0422, BUG-1044
---

## Report
During a long session with object churn, the host retains obsolete field snapshots per guest until a world or player reset. This increases memory use with the number of past object identities.

## Root cause
fields.cpp:150-190 keys sent values by the full object serial, kind and field. Values aged at least four seconds always require refresh. The normal cleanup at 206 drops departed players while older entries of a connected guest remain, even after their objects disappear.

## Fix
Extracted `fields::HostSentCache` and `fields::sent_key` into `mods/coop/fields.h` and wired `mods/coop/fields.cpp` to sweep expired entries (`now - t >= kRefresh`, 4.0 s) after processing all field kinds on a bounded cadence (`kSentPruneEvery = 4.0` s) alongside departed-guest removal, dropping empty per-guest maps and resetting sweep state on `clear()` (`on_world_change` / `on_session_end`). Full 32-bit serial keying (`obj_id << 32 | kind << 24 | field << 16`) and unconditional 4-second refresh semantics remain unchanged.

## Verification
- Pre-fix FAIL (`29df65b7` + `fields_host_cache_expiry_bug2137` in `tests/core_tests.cpp` under ASan+UBSan+LSan): 56 stable objects kept 56 entries (8.01 ms), while 56 churning world objects over 600 passes (3 guests) accumulated `final=33600 peak=33600` entries per guest (38.01 ms) and failed 7 expiry/bound checks.
- Post-fix PASS (`72981df2`): `core_tests` passes under ASan+UBSan+LSan and TSan. Across 600 passes with 3 guests, transmitted wire bytes (`1018800` bytes under churn and stable control including 4.0 s refreshes) matched the unpruned reference byte-for-byte; stable objects kept 56 entries (74 sweeps, 7.64 ms); churning objects plateaued at `final=840 peak=840` entries per guest (`98280` expired entries pruned across 74 bounded sweeps, 37.27 ms); full 32-bit serial collisions (same low 16 bits, distinct high bits), exact 4.0 s refresh boundary (`3.99` vs `4.00`), departed-player cleanup, and `clear()` all passed. `make -j$(nproc)`, `make test-win`, `npc_tests`, `civ_tests`, and all lints pass.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed in 72981df2 on fix/l4-bound; verified with tests/core_tests.cpp (ASan+UBSan+LSan, TSan), Windows cross-build, and repo linters.
- 2026-12-30: released in 0.8.16.
