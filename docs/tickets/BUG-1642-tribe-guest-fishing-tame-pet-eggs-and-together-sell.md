---
id: BUG-1642
title: "Tribe: Fishing, friendly animal taming (Action 25), pet eggs, and Together tool-shack sell fail for guests"
status: open
kind: bug
stage: Tribe
reported: 2026-12-09
source: Pass 2 forensic audit of Tribe stage and SporeApp.exe (BT_Fish, DoActionGeneric, nest.cpp, tribe_rivals.cpp)
role: guest
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1586
---

## Report
Four core Tribe Stage actions work natively on Host but are broken for Guests:
1. **Fishing (`CitizenAction 1 Fish`, Together & Rivals):** Every guest fishing order cancels immediately on Host and citizens stand idle.
2. **Recruiting already-friendly (`rel == 6`) wild animals (`CitizenAction 25 Tame`, Together & Rivals):** Clicking a second animal of a domesticated species or a Creature-allied species fails to domesticate it into the pen on Host.
3. **Domesticated pet eggs (`cEgg`, Together & Rivals):** Guests never see or collect eggs laid by domesticated pets in either Host's or their own pen.
4. **Selling/demolishing tool shacks in Tribe Together:** Deleting a tool shack on a Guest refunds food to the shared pool via `shared.cpp`, then Host's `worldobj` snapshot respawns the tool shack 1 s later (blocking demolition and enabling repeatable food duplication).

## Root cause
1. `DoActionGeneric` (`0x00CD1191..0x00CD11C1`) passes the fishing hotspot `Vector3` inside stack `App::Property` (type `0x31`, param 5 of `DoActionForAllSelected`). `mods/coop/tribe.cpp:794-835` (`h_DoActionForObjects`) ignores param 5 and sends `pos = {0,0,0}`, and `mods/coop/tribe_host.cpp:779` passes `nullptr`, causing `BT_Fish` (`0x00DBE8A0`) to call `CancelAction(citizen, 1)`.
2. `DoActionGeneric` (`0x00CD13F2`) calls `DomesticateAnimal(animal, GetPlayerTribe())` (`0x00DB5E10`) directly before issuing `Action 25`. `Action 25` itself never calls `DomesticateAnimal`, so relaying only `CMD_ACTION(25)` runs on an undomesticated wild animal on Host.
3. `mods/coop/nest.cpp:206-259` (`make_mirror`) drops pet eggs on Guests because `tribe+0x19CC` (`mpDomesticatedAnimalsHerd`) is never created locally on Guests, so `local_herd(e.home, e.family)` returns `nullptr`.
4. `mods/coop/tribe_rivals.cpp:988-1010` (`h_CommunityEditorSell`) only intercepts guest tool sells when `tribe_rivals::active()` is true, leaving Together mode unhooked while `worldobj.cpp:529` (`tool_acted`) returns `false`.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 2 forensic Tribe audit.
