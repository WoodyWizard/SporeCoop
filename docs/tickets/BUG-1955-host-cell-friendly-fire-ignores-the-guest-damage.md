---
id: BUG-1955
title: Host Cell friendly fire ignores the guest damage cap and can land after the setting is off
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Gameplay audit following BUG-1685 and BUG-1705
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: dc934344
tests: tests/cell_tests.cpp, tests/cell_rivals_tests.cpp
switch: none (native handler comparison against 8154ac1d)
signature:
docs:
related: BUG-1511, BUG-1685, BUG-1705, BUG-1956
---

## Report
A high-damage friendly hit from the host can take more HP from a guest than the same hit in reverse. A player hit still in transit can also land after the receiving game turns off friendly fire or switches to Rivals.

## Root cause
The host relay caps guest hits at 10. Direct hits sent by the host bypassed that path and could send up to 255. The guest applied the entire reported amount to its own avatar without checking the current game mode or friendly fire setting.

## Fix
Use the Together damage cap for outgoing friendly hits. When the message carries a player ID, recheck friendly fire, mode, attacker and damage at the guest before applying it. Keep the untagged legacy path compatible with forwarded NPC bites. It cannot reliably distinguish an older player hit from an NPC bite.

## Verification
- FAIL at 8154ac1d in `out/dec19c/early/cell_before.log`. A native probe of send_pvp_hit and the guest receive and damage handlers sent 48 damage and reduced 50 HP to 2. A pending 8-point hit still landed after switching friendly fire off or entering Rivals.
- PASS in `out/dec19c/early/cell_after.log` under ASan and UBSan. The same hit left 40 HP, including when receiving a tagged hit from an older host. Both changes of rules prevented damage. The original untagged NPC bite still took 14 HP and a relayed 4-point hit kept the correct attacker. Portable suites passed in `out/dec19c/early/cell_tests.log` and `out/dec19c/early/cell_rivals_tests.log`.

## History
- 2026-12-19 Reproduced with simulated avatars, corrected in dc934344 and covered by native regressions.
- 2026-12-19: released in 0.8.9.
