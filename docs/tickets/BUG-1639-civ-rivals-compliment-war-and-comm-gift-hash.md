---
id: BUG-1639
title: "Civ Rivals: Compliment (0x0526E4E5) declares War and comm-screen Give Gift (0x0526E4F2) burns guest money"
status: open
kind: bug
stage: Civ
reported: 2026-12-09
source: player report + forensic disassembly of FUN_00CFF010 / FUN_00DCA740 and Spore_Game.package RelationshipEvents (i=0x4E5855B9)
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1581, BUG-1612
---

## Report
1. **Regression in 0.8.6:** Clicking **Compliment** on a Neutral rival player in the native Civilization comm screen immediately declares Rivals War instead of improving relations.
2. **Asymmetric native money gifting (Civ Rivals):** Giving Sporebucks via the native Civilization comm screen ("Give Gift" 1000 / 2000 / 4000 or "Pay Tribute") works from Host to Guest, but fails from Guest to Host and from Guest 1 to Guest 2 (the sender's money is deducted and vanishes while the recipient receives 0 Sporebucks).
3. **Host spice-derrick bribe accidentally gifts money:** When Host bribes/steals a Guest's spice derrick with an economic vehicle (`FUN_00DCA740`), the bribe cost is credited to the victim Guest with a `"Host gifted ..."` toast, whereas Guest -> Host and Guest 1 -> Guest 2 do not credit it.

## Root cause
Verified directly from `Spore_Game.package` (`t=0x00B1B104 g=0x0568DE14 i=0x4E5855B9`, `RelationshipEvents`) and GOG 2024 `SporeApp.exe`:
- `0x0526E4E5` is **Compliment** (`[+1.0, 0.0, 0.0, +1.0]`), NOT a war event. `mods/coop/civ_rivals_logic.h:1167` (`is_native_civ_war_event`) erroneously included `0x0526E4E5u` while omitting real war/betrayal events `0x0526E512` (`[-5.0, -1.0, -10.0]`) and `0x05ADB0AA` (`[-1.0, -3.0, -10.0]`).
- `0x0526E4FB` is **Hostile Spice-Derrick Bribe/Steal** (`[0.0, -1.0, -4.0]`, emitted only by `FUN_00DCA740` @ `0x00dca96c`), NOT diplomatic Give Gift. Real comm-screen Give Gift (1000/2000/4000 @ `0x00cff2fa`) and Pay Tribute (`0x23a2d684` @ `0x00cff749`) call `SpendMoney(player, amt)`, `AddMoney(target, amt, 1)`, and `ApplyRelationship(target, player, 0x0526E4F2, scale)`.
- Because `mods/coop/civ_rivals.cpp:1649` only matched `0x0526E4FB`:
  - Host -> Guest comm-screen gifts worked natively on Host because `AddMoney(target, amt, 1)` mutated Host's authoritative `target_civ->mWealth`.
  - Guest -> Host and Guest 1 -> Guest 2 comm-screen gifts skipped `on_rel_apply`, so 20 ms later `guest_flush_diplo_spend()` (`civ_rivals.cpp:1069`) sent bare `kSkDiploSpend` to Host, charging the sender without crediting the recipient.
  - Meanwhile on Host, `mods/coop/civ.cpp:1503` (`h_SpendMoney`) only called `note_local_spend` for `civ == my_civ()`, and `civ_rivals.cpp:1658` required `pb == (int)me`, creating the spice-derrick bribe asymmetry.

## Fix
Pending.
- Remove `0x0526E4E5u` from `is_native_civ_war_event()` and add `0x0526E512u` / `0x05ADB0AAu`.
- Match `0x0526E4F2u` for comm-screen Give Gift / Pay Tribute in `civ_rivals::on_rel_apply()`: on Guest, cancel `g_pending_diplo_spend` and relay `kSkDiploGift(target_pid, amt)` to Host; on Host, do NOT double-credit `target_pid` (native `AddMoney` already credited it), only broadcast assign + notice.
- Stop treating hostile spice-derrick bribe (`0x0526E4FB`) as a player gift; mark `g_assign_dirty` on Host when `h_SpendMoney` charges any guest rival civilization.

## Verification
Pending.

## History
- 2026-12-09: opened from player report and Pass 2 forensic audit of `FUN_00CFF010`, `FUN_00DCA740`, and `Spore_Game.package`.
