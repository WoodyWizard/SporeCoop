---
id: BUG-2122
title: Rejoin: a temporary read failure at first join replaces the remembered identity
status: fixed
kind: bug
stage: All
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: 77b3d8b1
tests: tests/store_tests.cpp, win_unit, rejoin_loop, rejoin_saved_puppet, own_progress_rejoin, party_rejoin_net
switch: none (portable rejoin::SessionState and PendingJoin retry invariant; no runtime disable switch)
signature:
docs:
related: BUG-1135, BUG-1424
---

## Report
The previous identity of one remembered host can be replaced after a transient read failure at join time. The unrelated entries survive and the host-side progress may still exist under the previous identity.

## Root cause
The lookup path in rejoin.cpp:168-175 opened the kept file up to three times (canonical, trimmed, raw) and returned the same 0 absence result for unreadable and missing data. With a fresh process and empty slot, join_token minted a new identity. After reading recovered, clear(true) saved the replacement at lines 296-309.

## Fix
Added portable `rejoin::SessionState`, `rejoin::JoinLookup`, `rejoin::TokenSource`, `rejoin::find_forms`, and `rejoin::PendingJoin` in `mods/coop/rejoin_kept.h`, wired `mods/coop/rejoin.cpp` to use them, and updated `mods/coop/session_glue.cpp` around `do_join`:
- Reads at most one consistent kept-file image per lookup attempt and searches canonical, trimmed, and raw address forms in order.
- Respects valid crash-recovery slot identities and in-memory session identities without failing on disk lock.
- Distinguishes missing entry, missing file, corrupt file, and transient unreadable file (`DiskRead::Unreadable`) and propagates `JoinLookup` to `session_glue.cpp`.
- On transient `DiskRead::Unreadable` at first join, neither mints nor writes a replacement identity; schedules a bounded non-blocking frame retry (`PendingJoin`, 5 retries at 0.15 s intervals). On exhaustion keeps the disk file intact and prompts the user to retry.
- Cancels pending retry on different host, player name change, profile change, session start, or explicit leave; preserves the existing exit write guard (`disk_put_may_write`).

## Verification
- Unit FAIL-before: extracted pre-fix lookup logic in `tests/store_tests.cpp` (`test_rejoin_transient_read`) failed with 22 failures reproducing replacement identity minting, disk overwrite on exit, and multi-read lookups.
- Unit PASS-after: `make build/host/asan-ubsan/store_tests && ./build/host/asan-ubsan/store_tests` passed all checks (ASan/UBSan clean), covering two-process restart recovery, persistent failure exhaustion, cancellation triggers, cold first join, legacy spelling order on a single read, damaged file `.bad` handling, exit-only failure guard, and slot/in-memory identity preservation.
- Live lab PASS:
  - `out/lab/20261228-014204`: `win_unit` PASSED (native Windows unit suite under Wine).
  - `out/lab/20261228-014250`: `rejoin_loop`, `rejoin_saved_puppet`, `own_progress_rejoin`, and `party_rejoin_net` PASSED (normal live rejoin and slot recovery flows, 0 faults).
- Unrun live edge: live synthetic Win32 `ReadFile` failure injection inside a running Spore process was not run; transient read-failure retry and identity preservation are verified FAIL->PASS on production `rejoin::SessionState` / `PendingJoin` in `tests/store_tests.cpp`.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented `rejoin::SessionState` and `rejoin::PendingJoin` fix on `cq/w1-civ-rejoin` (`77b3d8b1`) and verified FAIL->PASS in `tests/store_tests.cpp`.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab rejoin and `win_unit` PASS (`out/lab/20261228-014204`, `out/lab/20261228-014250`), noting the unrun live synthetic Win32 `ReadFile` injection edge.
- 2026-12-28: released in 0.8.15.
