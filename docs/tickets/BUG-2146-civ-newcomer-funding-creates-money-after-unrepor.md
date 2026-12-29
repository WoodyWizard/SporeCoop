---
id: BUG-2146
title: Civ newcomer funding creates money after unreported local planner spending
status: open
kind: bug
stage: Civ
reported: 2026-12-29
source: Post-release code review and isolated wallet model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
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
Open. Credit the host contribution immediately. Settle each guest contribution once against the amount that guest actually paid. Cover a late or repeated report and a donor leaving during settlement.

## Verification
Use a host with 1200 Sporebucks, one guest A and a first-time guest B, with no income or other transactions. A joins and reports 600 at time 10.01. Model one accepted 500-Sporebuck turret purchase by A before the next report. Run A's wallet tick immediately before B joins.

- B joins at 12.00. The host expects 600 and asks A for 200. A has 100. The final balances are host 400, A 0, B 400. Total 800, expected 700.
- B joins at 12.02 instead. A has reported 100. The final balances are host 400, A 67, B 233. Total 700.
- Without a purchase, the early join gives 400 each. Delaying the planner change notice until after the early join with the purchase still gives a total of 800.

An isolated C++ model exercised the extracted wallet handlers, guest tick, planner settlement and production message codec with simulated game money and in-memory delivery. After subsequent reports the host ledgers and kept balances matched each guest, with no rejected reports. The native purchase and actual join timing still need a three-player game test.

## History
- 2026-12-29: Opened after the isolated check at c4c41e0d.
