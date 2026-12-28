---
id: BUG-2120
title: Civ: a credit can supersede an adopted wallet waiting for editor exit
status: fixed
kind: bug
stage: Civ
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: 2a71588b 7bd2bed1 2902ce7f
tests: tests/civ_tests.cpp, civ_own_money, civ_own_money_merge, civ_own_money_old, civ_transfer_ui, civ_guest_editors, tools/tests/coop_civ_own_money.py
switch: none (portable civwallet::GuestWallet state machine invariant; no runtime disable switch)
signature:
docs:
related: BUG-1482, BUG-1500
---

## Report
An active guest can lose the adopted balance when the host credits the guest during an editor visit. The host saves the incorrect amount after accepting the next report.

## Root cause
The deferred K_SET is skipped if K_ADD advances g_applied before tick (civ_wallet.cpp:722-753,831-845). In addition, K_ADD only deferred when civ::player_civ() was null instead of gating on live modes::kCiv, allowing Editor mutations while player_civ remained non-null, and on_message did not check world epoch before accepting messages. The add used the previous balance, and the report for the newer sequence was accepted at lines 683-699 with the difference recorded as spending.

## Fix
Added portable `civwallet::GuestWallet` in `mods/coop/civ_wallet_logic.h` and wired `mods/coop/civ_wallet.cpp` to use it:
- Tracks `accepted_seq` separately from `applied_seq` (committed to live `cCivilization+0x98`).
- Commits only when `game::mode_id() == modes::kCiv && civ::player_civ() != nullptr`; never mutates `civ+0x98` in an Editor.
- A newer `K_SET` replaces any pending base and clears older pending deltas; subsequent `K_ADD` deltas fold onto the pending base (or live balance when delta-only, preserving local spending) step-by-step with `civwallet::stored_money`.
- Bounds deferred deltas (`kMaxPendingOps = 256`) and requests an authoritative `K_ASK` resync on overflow while rejecting stale pre-resync ops.
- Always flushes pending operations before emitting `K_REPORT`, and rejects duplicate, stale, and old-world packets.

## Verification
- Unit FAIL-before: extracted pre-fix guest wallet logic in `tests/civ_tests.cpp` failed with 51 failures reproducing 2600 instead of 23600 across missing-civ editor, non-null-civ editor, and credit-before-return-tick variants, plus cap/rounding, local spending, old-world, and overflow cases.
- Unit PASS-after: `make build/host/asan-ubsan/civ_tests && ./build/host/asan-ubsan/civ_tests` passed all checks (ASan/UBSan clean), verifying 23600 on guest, host ledger, two store saves/reloads, and reconnect.
- Live lab PASS:
  - `out/lab/20261228-014250`: `civ_own_money`, `civ_own_money_merge`, `civ_own_money_old`, and `civ_transfer_ui` PASSED.
  - `out/lab/20261228-032148`: `civ_guest_editors` PASSED (with `9ed2fca7` fixing the Civ Editor `04BF38A7` pause leak under `core.no_mp_pause`).
  - Live standalone Wine run on `2902ce7f` (lane 2): `tools/tests/coop_civ_own_money.py --case adopt_editor` PASSED (24600 -> 24600 across editor + host credit + rejoin, 0 faults).

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented `civwallet::GuestWallet` fix on `cq/w1-civ-rejoin` (`2a71588b`), verified FAIL->PASS in `tests/civ_tests.cpp`, and extended `tools/tests/coop_civ_own_money.py` (`--case adopt_editor`).
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`, `out/lab/20261228-032148`) and standalone Wine `--case adopt_editor` PASS on `2902ce7f`.
- 2026-12-28: released in 0.8.15.
