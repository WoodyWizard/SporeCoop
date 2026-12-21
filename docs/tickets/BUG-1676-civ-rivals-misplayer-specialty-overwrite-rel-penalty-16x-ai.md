---
id: BUG-1676
title: "Civ Rivals: mIsPlayer (+0x89) engine asymmetries overwrite Guest captured city specialty (0x00BE8BEA), add -3.0 NPC penalty (0x00D00A24), and give 16x NPC attack priority (0x00BFACFA)"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-09
source: Cluster B disassembly audit of SporeApp.exe (0x00BE8A20, 0x00D009B0, 0x00D02090, 0x00BFA7A0, 0x00BF8580)
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 3ec3e930, ef65d895
tests: rivals_civ, rivals_civ_spec_sw, rp_rivals_planners, tests/civ_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1549, BUG-1581, BUG-1640
---

## Report
Because Guest nations on Host keep `cCivilization+0x89 (mIsPlayer) == 0` (`cCity+0x33C == 0`), three severe native `SporeApp.exe` branches penalize every Guest relative to Host:
1. **`cCity::ChangeOwner` (`0x00BE8BEA..0x00BE8C31`) forcibly overwrites Guest captured cities' specialty before the Keep/Convert dialog:** Because `city+0x33C == 0`, Spore executes the NPC auto-convert branch (100% for Military/Economic captors, 50% for Religious) and calls `cCity::SetSpecialty(city, newCiv->primarySpecialty, 0)` (`0x00BE7520`). When Guest clicks "Keep" (`take == false`), `host_specialty_answer` (`civ.cpp:2019`) is a no-op, so Military & Economic Guests can NEVER keep a different-specialty city.
2. **Hidden permanent `-3.0` (`-30` UI, `-5.0` on Easy) NPC-vs-NPC hostility penalty on every Guest <-> NPC & Guest 1 <-> Guest 2 pair:** `FUN_00D009B0` (`0x00D00A24..0x00D00A44`) subtracts `3.0f` whenever `civA+0x89 == 0 && civB+0x89 == 0`, while `FUN_00D02090` (`0x00D021F4`), `FUN_00D00CA0` (`0x00D00CF3`), `FUN_00D042D0` (`0x00D04623`), and `CalculateRelationshipAbsolute` (`0x00D05D15`) only apply Easy/Hard bonuses and truce floors when `civB+0x89 != 0`.
3. **NPC Civ AI targets Guest cities `16x` more aggressively than Host cities (`FUN_00BFA7A0` @ `0x00BFACFA` multiplies score by `16.0f` when `mIsPlayer == 0`)** and picks Guests as `+0x46C` arch-rival while exempting Host (`FUN_00BF8580` @ `0x00BF8649`).

## Root cause
- `SporeCoop` only compensated `VehicleSlotsLeft` and `AddMoney` for Guest `mIsPlayer == 0`, leaving `ChangeOwner`, relationship calculators, and AI target scoring biased against Guests.

## Fix
- Hooked `Simulator::cCity::ChangeOwner` (`h_CityChangeOwner`) in `mods/coop/civ_rivals.cpp` to preserve captured city specialty for Guest captors until the Keep/Convert choice resolves.
- Hooked `RelCalc_SizeAndNpcPenalty` (`0x00D009B0`), `RelCalc_SpecialtyCompat` (`0x00D02090`), `RelCalc_NemesisPenalty` (`0x00D00CA0`), and `RelCalc_BorderTension` (`0x00D04360`) in `mods/coop/civ_rivals.cpp` (`call_rel_calc_guest_parity()`) to temporarily spoof `civB+0x89 = 1` for Guest nations and remove the `-3.0` NPC-vs-NPC hostility penalty.
- Hooked `CivAI_PickAttackTarget` (`0x00BFA7A0`, `h_PickAttackTarget`) and `CivAI_PickNemesis` (`0x00BF8580`, `h_PickNemesis`) in `mods/coop/civ_rivals.cpp` to temporarily spoof Guest nations `mIsPlayer (+0x89) = 1`, eliminating 16x NPC attack weighting and arch-rival bias against Guests.
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_civ_spec_sw`; `145728` `rivals_civ`, `rp_rivals_planners`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_civ_spec_sw), out/lab/20261209-145728 (rivals_civ, rp_rivals_planners).

## History
- 2026-12-09: opened from Cluster B engine ownership disassembly audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
