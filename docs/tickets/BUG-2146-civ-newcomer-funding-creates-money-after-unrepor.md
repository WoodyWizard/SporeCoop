---
id: BUG-2146
title: Civ newcomer funding creates money after unreported local planner spending
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Post-release code review and isolated wallet model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-buy
commits: 3bb2aa5c
tests: tests/civ_tests.cpp (test_bug2146_civ_newcomer_funding), tests/store_tests.cpp
signature:
docs:
related: BUG-1468, BUG-1724, BUG-1812, BUG-2120
---

## Report
In Civ Together with `civ.own_money` enabled, a new player joining just after another guest spends money in the city planner can increase the combined wallet balance. All three players can agree on the inflated total even after the next reports.

## Root cause
The guest pays locally in Together. Successful planner changes call `together_note_build_settled` (mods/coop/civ.cpp:6074,6143-6147). On the host, `host_note_planner_settle` updates the refund pool but leaves the guest ledger unchanged (mods/coop/civ_wallet.cpp:406-423).

A first `K_ASK` from a different player can arrive before the next two-second `K_REPORT` (civ_wallet.cpp:23,825-829). `host_ask` uses the old ledger, sends a negative `K_ADD` to the paying guest and sends the full planned amount to the newcomer in `K_SET` (642-664). `GuestWallet::on_add` clamps the debit at zero (civ_wallet_logic.h:449-462). The host accepts that lower balance on the next report without adjusting the newcomer's credit.

## Fix
Changed Civ newcomer funding in `mods/coop/civ_wallet.cpp` so the host credits only its own deduction immediately and forwards each donor guest's contribution only once that donor settles the actual post-clamping amount paid:

- In `host_ask`, `K_SET` grants the newcomer only `sp.host_deduct` immediately while each donor guest's `K_ADD(-d)` is allocated an op sequence (`host_op_seq`) and tracked in `g_pending_donor_debits` (`donor`, `seq`, `requested`, `recipient`, `recipient_key`).
- On the guest, mirrored pending ops in `g_guest_pending_meta` so both immediate `on_add` and deferred editor-return `flush` compute exact step-by-step post-clamping `actual_paid = max(0, bal - next)`, trigger an immediate `K_REPORT`, and append optional backward-compatible trailing `CWDR` debit receipts (`0x52445743u`, cleared on reliable send; ignored by legacy `0.8.15` hosts without changing `net/messages.def`).
- On host `K_REPORT`, settled each pending donor debit with `pit->seq <= op.seq` exactly once (never settling `pit->seq > op.seq` from an earlier unrelated balance report), clamping the reported receipt to `[0, requested]` (with a conservative legacy fallback for `0.8.15` donors that credits `requested` only when the donor had no prior spend credit and still has positive balance after the debit, else `0.0`), adjusting `verified_spend_pool` by any clamp shortfall, and crediting the online recipient (matching key), kept balance `g_kept[recipient_key]`, or refunding the donor if neither exists.
- Cancelled unsettled donor debits and backed out unconfirmed funding debits from `g.led.sent` before keeping balances on donor disconnect (`forget_guest_slot`), `peer_elsewhere`, Civ epoch change, session reset, store switch, and adoption.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/civ_tests.cpp` (`test_bug2146_civ_newcomer_funding`) compiling production `mods/coop/civ_wallet.cpp` directly (`CIV_WALLET_RUNTIME_ONLY`) with wire codec round-trips across early/late join, both planner notice orders, full 600 spend, delayed donor + unrelated balance reports, duplicate reports, donor disconnect before/after report, recipient disconnect, editor-deferred debit flush, and legacy 0.8.15 donors, plus `tests/store_tests.cpp`; live three-player Wine lab check queued for integration pass.
switch: civ.own_money (existing Civ per-player wallet mode; settled donor contribution accounting is unconditional whenever civ.own_money is active)
- Pre-fix FAIL (ASan+UBSan against unmodified `mods/coop/civ_wallet.cpp`): `civ_tests` reported `24 FAILED` (controls 1-2 passed: no spend yields 400/400/400 = 1200, post-report join yields 400/67/233 = 700; all regressions failed including 1200 -> A spends 500 -> B joins early giving 800 instead of 700 in both planner notice orders, full 600 spend creating 200, delayed/unrelated reports, duplicate reports, disconnected donor/recipient, editor-deferred debit, and legacy 0.8.15 donor).
- Post-fix PASS (`3bb2aa5c`, ASan+UBSan): `civ_tests: all passed`, `store_tests: all passed`, `tribe_tests: all passed`.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, `msg_manifest.py check`, and `refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened after the isolated check at c4c41e0d.
- 2026-12-30: Fixed in `3bb2aa5c` on `fix/l5b-buy` and verified under ASan+UBSan `civ_tests` (compiling production `civ_wallet.cpp`), `store_tests`, and Windows `-Werror` cross-build.
- 2026-12-30: released in 0.8.16.
