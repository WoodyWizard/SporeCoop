---
id: BUG-2134
title: Civ: wallet records can cross slots when a save opens the next store before the wallet tick
status: open
kind: bug
stage: Civ
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1499, BUG-1724, BUG-2120, BUG-2127
---

## Report
If saving is the first operation to open slot B before the Civ wallet tick, a balance from slot A can be collected into B for the same guest. This is a conditional ordering risk.

## Root cause
StoreHost::after_save opens the destination, calls opened_by_save and immediately collects feature records (player_store.h:864 and store.cpp:383). The Civ wallet registers a save callback and adoption logic but no opened callback (civ_wallet.cpp:589). Its refresh and stale guest invalidation are in host_store_tick (503). disk_save (576) can collect the prior in-memory wallets first.

## Fix
Open. Bind wallet state to the full resolved slot and store generation. Refresh or hold collection when a save opens a different store. Keep first binding and same-slot reopening distinct. Test both with and without an active guest.

## Verification
Use two stores with the same planet name and guest key, balances 11100 and 22200. Open A normally and make a save open B first. The extracted store and wallet callbacks with the current StoreHost and an in-memory disk read back 11100 in B, or 33300 with an active guest ledger in A. Running the B wallet tick before saving retained 22200 in both controls. Test a real slot transition and Save and Quit before drawing conclusions on reachability.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
