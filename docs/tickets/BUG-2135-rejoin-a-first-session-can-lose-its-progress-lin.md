---
id: BUG-2135
title: Rejoin: a first session can lose its progress link on a recovery slot or exit read failure
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-read
commits: 06c07511
tests: tests/store_tests.cpp
switch: none (portable rejoin::SessionState slot-read and confirmed-exit persistence invariant; no runtime disable switch)
signature:
docs:
related: BUG-1135, BUG-1498, BUG-2122
---

## Report
In a first session without a persistent entry yet, one failed recovery-slot read after a crash or one failed kept-file read during exit can break the link to the original host-side progress on restart.

## Root cause
read_slot in rejoin.cpp:88 returns zero both for absence and for an I/O error. The normal kept-file retry cannot recover an entry that was never persisted. On clean exit disk_put (157) returns without recording a failed update. SessionState::clear (rejoin_kept.h:404) then clears the recovery slot regardless of the write outcome.

## Fix
Updated `mods/coop/rejoin_kept.h` and `mods/coop/rejoin.cpp`:
- Added `rejoin::SlotRead` (`Ok`, `Empty`, `Unrelated`, `Unreadable`) and `rejoin::SlotResult`, reading the
  recovery slot once per lookup and distinguishing I/O errors or transient profile-path unavailability from
  empty or unrelated-pair entries.
- Extended `JoinLookup` with `SlotRead slot` so `JoinLookup::unreadable()` returns true on temporary
  recovery-slot unavailability, feeding `PendingJoin`'s bounded retries (`kMaxRetries = 5`, `0.15 s` delay)
  without minting or overwriting the slot.
- Stopped `open_slot` from permanently caching transient `SHGetFolderPathW` failures.
- Propagated `bool` persistence outcomes from `disk_save` (with `MOVEFILE_WRITE_THROUGH`) and `disk_put`, and
  tracked `SessionState::slot_owned` so `SessionState::clear` only erases the recovery slot once clean-exit
  persistence is durably confirmed, never erases an unrecovered slot after a failed lookup, and preserves
  explicit forget (`keep == false`), `net.rejoin_disk off`, and `KeptFile` TTL retention rules.

## Verification
- Pre-fix FAIL (`fbb6ba6b`, `tests/store_tests.cpp` `test_rejoin_first_session_recovery_bug2135` under
  ASan+UBSan): failed 3 checks (`second.unreadable() && io.slot_token == first.token`,
  `io.slot_token == first.token && io.disk_peek(host_b, name) == 2001`, and
  `third.ok() && third.token == first.token && io.disk_peek(host_b, name) == 2001`, `exit_code=1`) while both
  no-error controls (normal crash recovery and normal clean exit) passed.
- Post-fix PASS (`06c07511`, ASan+UBSan): `tests/store_tests.cpp` (`test_rejoin_first_session_recovery_bug2135`
  and `test_rejoin_transient_read`) and `tests/space_tests.cpp` all pass, verifying one-shot recovery-slot read
  failure with bounded `PendingJoin` retry recovery, persistent slot read exhaustion leaving the unrecovered
  slot intact across exit, clean-exit kept-file read failure and write failure preserving the recovery slot
  until durable confirmation, unrelated-host and different-name isolation, explicit forget, `net.rejoin_disk`
  off, TTL expiry, and both no-error controls (`store_tests: all passed`, `space_tests: all passed`).
- Build and lint PASS: `make -j$(nproc) coop` (zero warnings with `-Werror`), `fixes_tests`,
  `python3 tools/ratchet_lint.py`, `python3 tools/labimpact.py --check`, and
  `python3 tools/refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed in 06c07511 on fix/l3-read; verified FAIL -> PASS with `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
