---
id: BUG-2120
title: Civ: a credit can supersede an adopted wallet waiting for editor exit
status: open
kind: bug
stage: Civ
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch: cq/w1-civ-rejoin
commits:
tests: tests/civ_tests.cpp, tools/tests/coop_civ_own_money.py (--case adopt_editor)
signature:
docs:
related: BUG-1482, BUG-1500
---

## Report
An active guest can lose the adopted balance when the host credits the guest during an editor visit. The host saves the incorrect amount after accepting the next report.

## Root cause
The deferred K_SET is skipped if K_ADD advances g_applied before tick (civ_wallet.cpp:722-753,831-845). In addition, K_ADD only deferred when civ::player_civ() was null instead of gating on live modes::kCiv, allowing Editor mutations while player_civ remained non-null, and on_message did not check world epoch before accepting messages. The add used the previous balance, and the report for the newer sequence was accepted at lines 683-699 with the difference recorded as spending.

## Fix
Unit-verified (live lab pending). Added portable `civwallet::GuestWallet` in `mods/coop/civ_wallet_logic.h` and wired `mods/coop/civ_wallet.cpp` to use it:
- Tracks `accepted_seq` separately from `applied_seq` (committed to live `cCivilization+0x98`).
- Commits only when `game::mode_id() == modes::kCiv && civ::player_civ() != nullptr`; never mutates `civ+0x98` in an Editor.
- A newer `K_SET` replaces any pending base and clears older pending deltas; subsequent `K_ADD` deltas fold onto the pending base (or live balance when delta-only, preserving local spending) step-by-step with `civwallet::stored_money`.
- Bounds deferred deltas (`kMaxPendingOps = 256`) and requests an authoritative `K_ASK` resync on overflow while rejecting stale pre-resync ops.
- Always flushes pending operations before emitting `K_REPORT`, and rejects duplicate, stale, and old-world packets.

## Verification
- Unit FAIL-before: extracted pre-fix guest wallet logic in `tests/civ_tests.cpp` failed with 51 failures reproducing 2600 instead of 23600 across missing-civ editor, non-null-civ editor, and credit-before-return-tick variants, plus cap/rounding, local spending, old-world, and overflow cases.
- Unit PASS-after: `make build/host/asan-ubsan/civ_tests && ./build/host/asan-ubsan/civ_tests` passed all checks (ASan/UBSan clean), verifying 23600 on guest, host ledger, two store saves/reloads, and reconnect.
- Added `--case adopt_editor` to `tools/tests/coop_civ_own_money.py` for live lab verification.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented `civwallet::GuestWallet` fix on `cq/w1-civ-rejoin`, verified FAIL->PASS in `tests/civ_tests.cpp`, and extended `tools/tests/coop_civ_own_money.py` (`--case adopt_editor`). Status remains open pending live lab run.
