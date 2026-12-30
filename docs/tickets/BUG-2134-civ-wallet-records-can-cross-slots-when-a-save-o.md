---
id: BUG-2134
title: Civ: wallet records can cross slots when a save opens the next store before the wallet tick
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bind
commits: 56084d4c
tests: tests/store_tests.cpp
switch: store.save_opened
signature:
docs:
related: BUG-1499, BUG-1724, BUG-2120, BUG-2127
---

## Report
If saving is the first operation to open slot B before the Civ wallet tick, a balance from slot A can be collected into B for the same guest. This is a conditional ordering risk.

## Root cause
StoreHost::after_save opens the destination, calls opened_by_save and immediately collects feature records (player_store.h:864 and store.cpp:383). The Civ wallet registers a save callback and adoption logic but no opened callback (civ_wallet.cpp:589). Its refresh and stale guest invalidation are in host_store_tick (503). disk_save (576) can collect the prior in-memory wallets first.

## Fix
Updated `mods/coop/civ_wallet.cpp` to bind Civ wallet persistence authority by full normalized slot
(`g_store_world`), store open serial (`g_store_serial`), and Civ stage epoch (`g_bound_epoch` /
`g_provisional_epoch`):
- Registered `host_store_tick` as `Feature::opened` in `store::add` and called it at the top of `host_ask`, so
  save-driven slot opens and early `K_ASK` requests rebind to the destination store before collecting or serving
  kept balances.
- Guarded `disk_save` to hold collection whenever `&s != store::world()`, `!g_store_serial`,
  `g_store_serial != store::serial()`, or `g_store_world != s.world` (protecting even when `store.save_opened`
  is disabled).
- Distinguished first binding of a brand-new unsaved Civ campaign (preserving matching-epoch provisional
  wallets) and same-slot live reopening (same Civ epoch) from a genuine slot switch or Civ epoch reload (which
  clears active guest `have` flags, spend pools, pending refunds, and stale `g_kept` entries).

## Verification
- Pre-fix FAIL (`9dbac0f5`, `tests/store_tests.cpp` `test_civ_wallet_save_slot_switch_bug2134` under ASan+UBSan):
  9 failures across save-driven B open before wallet tick (both without live guest: B overwritten with 11100
  instead of 22200, and with live guest ledger 33300 in A: B overwritten with 33300), `save_opened` disabled
  guard (B overwritten with 33300), and same-slot reload across Civ epoch change, while tick-B-before-save
  controls retained 22200.
- Post-fix PASS (`56084d4c`, `tests/store_tests.cpp` and `tests/civ_tests.cpp` under ASan+UBSan):
  `store_tests: all passed` and `civ_tests: all passed`, verifying full A=11100 / B=22200 separation with and
  without active guest 33300 on both tick orders and with `store.save_opened` off, first binding of an unsaved
  Civ campaign (both active and departed guest via save or tick), stale provisional discard on epoch change,
  and same-slot live hold vs LoadGame epoch reload.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems).
- no-fail-run: live Wine lab control (`civ_own_money`) pending; pre-fix FAIL and post-fix PASS proved via
  native ASan+UBSan unit test exercising production `civ_wallet.cpp` callbacks and `pstore::StoreHost`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed in 56084d4c on fix/l4-bind; verified pre-fix FAIL -> post-fix PASS in `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
