---
id: BUG-1948
title: Tribe Social mode still offers Attack against a partner with friendly fire enabled
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Gameplay button audit following BUG-0899
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: ec409682
tests: ff_tribe
switch: tribe.ff_stance
signature:
docs:
related: BUG-0899
---

## Report
In Tribe Together with friendly fire on, select a member and switch the native HUD to Social.
Hovering a teammate still offers an attack on both games.

## Root cause
The friendly-fire cursor fallback in h_ChooseAction checked the selection and owner only.
Native action 0 in Social mode therefore became Attack (10).

## Fix
Require Attack mode before supplying the friendly-fire cursor. Keep explicit attack orders
and the existing friendly-fire damage rules.

## Verification
- FAIL in out/lab/20261219-134500, ff_tribe. The game reported Social mode but ChooseInputActionID returned 10 on host and guest.
- PASS in out/lab/20261219-134721. After the HUD buttons were clicked, Social returned 0 on both peers and Attack returned 10 on both. Both games showed member health dropping from 168 to 160 and from 112 to 104 in combat. Zero faults.

## History
- 2026-12-19: reproduced, fixed in ec409682 and verified in the lab.
- 2026-12-19: released in 0.8.9.
