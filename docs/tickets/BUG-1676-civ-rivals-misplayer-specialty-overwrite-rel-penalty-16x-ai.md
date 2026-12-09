---
id: BUG-1676
title: "Civ Rivals: mIsPlayer (+0x89) engine asymmetries overwrite Guest captured city specialty (0x00BE8BEA), add -3.0 NPC penalty (0x00D00A24), and give 16x NPC attack priority (0x00BFACFA)"
status: open
kind: bug
stage: Civ
reported: 2026-12-09
source: Cluster B disassembly audit of SporeApp.exe (0x00BE8A20, 0x00D009B0, 0x00D02090, 0x00BFA7A0, 0x00BF8580)
role: guest
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Cluster B engine ownership disassembly audit.
