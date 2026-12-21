---
id: BUG-1639
title: "Civ Rivals: Compliment (0x0526E4E5) declares War and comm-screen Give Gift (0x0526E4F2) burns guest money"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-09
source: player report + forensic disassembly of FUN_00CFF010 / FUN_00DCA740 and Spore_Game.package RelationshipEvents (i=0x4E5855B9)
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 1c3a1842, ef65d895
tests: civ_coop, rivals_civ, rivals_civ_spec_sw, tests/civ_tests.cpp, tests/civ_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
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
- Updated `is_native_civ_war_event()` in `mods/coop/civ_rivals_logic.h` to remove Compliment (`0x0526E4E5u`), add real war/betrayal events (`0x0526E512u`, `0x05ADB0AAu`), and define `kEventCivDiplomaticGift` (`0x0526E4F2u`) vs `kEventCivBribeDerrick` (`0x0526E4FBu`).
- Updated `civ_rivals::on_rel_apply()` in `mods/coop/civ_rivals.cpp` to match `0x0526E4F2u` for comm-screen Give Gift / Pay Tribute (canceling `g_pending_diplo_spend` and relaying `kSkDiploGift` on Guests; avoiding double-credit on Host and notifying only the pair via `notify_pair()`), and stopped treating spice-derrick bribe (`0x0526E4FB`) as a player gift.
- Updated `h_SpendMoney` in `mods/coop/civ.cpp` to call `civ_rivals::host_mark_assign_dirty()` when Host charges any player-owned rival civilization.
- Verification scope: New C++ unit assertions in `tests/civ_rivals_tests.cpp` (`1c3a1842`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `civ_coop`; `144554` `rivals_civ_spec_sw`; `145728` `rivals_civ`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (civ_coop), out/lab/20261209-144554 (rivals_civ_spec_sw), out/lab/20261209-145728 (rivals_civ).

## History
- 2026-12-09: opened from player report and Pass 2 forensic audit of `FUN_00CFF010`, `FUN_00DCA740`, and `Spore_Game.package`.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
