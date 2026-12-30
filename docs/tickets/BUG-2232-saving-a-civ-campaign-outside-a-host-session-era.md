---
id: BUG-2232
title: Saving a Civ campaign outside a host session erases persisted rival nation claims
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bind
commits: 15a79af3
tests: tests/civ_rivals_tests.cpp
switch: none (verified host publication authority invariant; no runtime disable switch)
signature:
docs:
related: BUG-1581, BUG-2005
---

## Report
Save a Civ Rivals campaign with a guest's nation, start a fresh session in the same campaign without
hosting, and save while still in Civilization. The next host reload loses the guest's claim, capital and
specialty selection and the linked owner marker.

## Root cause
mods/coop/savestrip.cpp:421-428 dispatches ordinary campaign saves. store.cpp:406 and player_store.h:856-879
exclude clients but allow Role::None. In civ_rivals.cpp:2294-2335 load_saved_nations_from_store requires a
host, while save_nations_to_store accepts a cold empty cache during kCiv whenever the old store has a
record. It encodes zero rows and removes the owner markers.

## Fix
Updated `mods/coop/civ_rivals.cpp` to track verified host store authority (`g_saved_store_serial`,
`g_saved_store_world`, and `g_saved_nations_authorized`):
- `load_saved_nations_from_store()` clears prior claims on a genuine slot switch, refuses to authorize when an
  existing `civ.rivals_nations` record has an unknown version (`ver != 1`) or fails to decode, and marks
  `g_saved_nations_authorized = true` only after a host cleanly binds and reads/initializes the verified store.
- `save_nations_to_store()` skips replacement unless `is_host()`, `g_saved_nations_authorized`, and the store
  pointer, open serial, and normalized slot all match. Authorized host sessions can still publish intentional
  empty deletions and Save & Quit flushes after `mode_id()` leaves `kCiv` (BUG-2005), while solo (`Role::None`),
  client (`Role::Client`), cold/unauthorized caches, and post-session solo saves preserve persisted claims and
  owner markers untouched.
- `reset_state()` clears authorization via `reset_saved_nations_store_authority(!keep_draft)`, and the adopt
  callback loads/authorizes before renaming keys.

## Verification
- Pre-fix FAIL (`8b5a6651`, `tests/civ_rivals_tests.cpp` `test_saved_nations_store_authority_bug2232` under
  ASan+UBSan): 5 failures: solo save in `kCiv` erased the persisted claim and owner marker, cold unauthorized
  host cache erased the persisted claim, host Save & Quit after mode change dropped authorized empty deletion,
  unknown `ver=2` record was overwritten, and slot switch A -> B copied A's claim into B, while host reload,
  client save, and authorized in-`kCiv` deletion controls passed.
- Post-fix PASS (`15a79af3`, `tests/civ_rivals_tests.cpp` under ASan+UBSan): `civ_rivals_tests: all passed`,
  verifying solo save, post-session solo save, client save, cold unauthorized host cache, unknown `ver=2` and
  undecodable v1 records all preserve persisted claims and markers, while host reload, authorized explicit
  deletion, host Save & Quit after mode change (both non-empty and empty deletion), and slot switch A -> B
  isolation all pass.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems).
- no-fail-run: live Wine lab control (`rivals_civ`) pending; pre-fix FAIL and post-fix PASS proved via native
  ASan+UBSan unit test exercising production `civ_rivals.cpp` callbacks, `NationMemory` codec, and
  `pstore::StoreHost`.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
- 2026-12-30: Fixed in 15a79af3 on fix/l4-bind; verified pre-fix FAIL -> post-fix PASS in `tests/civ_rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
