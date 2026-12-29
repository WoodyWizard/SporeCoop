---
id: BUG-2147
title: Cell: a world reload reuses guest meal IDs and silently drops fresh food or editor spends
status: open
kind: desync
stage: Cell
reported: 2026-12-29
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1707, BUG-2011, BUG-1249, BUG-0352
---

## Report
When a Cell host shares its save again in the same session, a guest can lose fresh meals and editor spends. The host treats each new meal number through the previous high point as a duplicate. Reloading both games still leaves a separate stale acknowledgement for editor spends. This affects shared progress. Rivals and Own Progress bypass the tested send paths.

## Root cause
The host can reshare a save without reloading its own world (coop_cmds.cpp:398-427, tools/tests/coop_cell_reload_join.py). A guest load triggers the local world change (coop.cpp:413-439). The cell.meals.world hook resets Meals, including its sequence counter (cellsync.cpp:1043-1055, cell_logic.h:155-181). On the host, the same hook runs only on its own world changes. It clears the meal maps but leaves g_spend_acked intact until a player leaves or the session ends (cellsync.cpp:2067-2079, 2732).

Food and editor spends use the same counter (cellsync_combat.cpp:81-96, cellsync.cpp:1993). The host rejects newer actions bearing old numbers before applying food or spend (cellsync.cpp:343-352, 2614-2622). Even after both world resets, spend_in still rejects spends under the previous spend acknowledgement (1867-1869). The host echoes its old numbers (cellsync_host.cpp:71-82, wsync.cpp:636-655), allowing the guest to discard its local pending amounts.

## Fix
Open. Keep a monotonic per-connection meal sequence through local world changes while clearing pending food and spend state for the old world. Reset the counter at session end. Align host food and spend acknowledgement lifetimes with that choice. Keep protection against duplicate messages. Test a guest-only reload separately from a simultaneous reload.

## Verification
In an isolated shared-DNA model, use separate host and guest world trackers, the production world-change callback, food and spend send/receive paths, and simulated Cell counters. Start at food 200, eat twice for 2 each and spend 5 DNA. The host reaches food 204, spent 5, acknowledgement 3. Replaying the last spend changes nothing.

Reload only the guest, then eat 2, spend 3 and eat 2. Both roles end at 204 and 5 with no pending spend, instead of 208 and 8. The fourth new message (ID 4) raises food to 206. Reloading both roles gave 208 and 5. An editor visit alone and a reload with the host's session spend reset each gave 208 and 8.

For a live regression extend cell_reload_join: use shared DNA, record guest meal and spend numbers before coop.save and coop.share, wait for the guest to load, repeat the actions and compare both games' actual counters.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live game or transport run.
