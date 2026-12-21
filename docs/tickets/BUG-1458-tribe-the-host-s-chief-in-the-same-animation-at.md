---
id: BUG-1458
title: Tribe: the host's chief in the same animation at the same moment stands another way on the guest, the staff on the other side (BUG-1072 seen again)
status: fixed
kind: desync
stage: Tribe
reported: 2026-11-23
source: lab
role: guest
versions: 0.7.16
fixed_in: 0.7.99
branch: rel/0.7.99
commits: 0fbe4926
tests: tribe_chief_hand, tribe_chief_hand_off
signature:
docs:
related: BUG-1072, BUG-0988, BUG-1069, BUG-1347
switch: tribe.hand_side
---

## Report
Key frame review of the 0.7.16 final check, lab 20261122-194210, the same camera on both games at the host's chief:
* `out/lab/20261122-194210/frames/sheets/072_tribe_mirror_stale_03_chief_t3.jpg`: both games report the chief in the same animation at the same moment
  (`host anim=04C6CB02 bhv=04C6CB02 hold=1 t=2.458; guest anim=04C6CB02 bhv=04C6CB02 hold=1 t=2.442`), but the host's
  chief stands bent forward with the staff raised to its left, the guest's copy upright with the staff to its right.
* `out/lab/20261122-194210/frames/sheets/057_tribe_chief_tracks_02_chief2.jpg`: the host's chief holds the staff on the left of the picture with its head
  turned away, the guest's copy on the right with its head to the side.
* Smaller differences of the same kind: tribe_mirror_hold 01 / 02 (swing / hold), tribe_own_outfitter 03, and in older
  runs tribe_chief_tracks 01 / 02 of lab 20261120-133703 and 20261121-003202.
This is BUG-1072's picture (fixed in 0.7.14 by tribe.mirror_phase_tracks); the test tribe_chief_tracks passes on its
track timing (183 of 190 samples within 0.3 s) while the frames still differ.

## Root cause
Not analysed. The phase of the tracks is right in the samples; the difference may be the heading of the copy, the
hand that holds the staff, or a blend / layer the track sync does not carry.

## Fix
- Synced Tribe member held-tool hand side and rebound hold modifiers onto the live main animation track across `mods/coop/tribe.cpp`, `mods/coop/tribe_anims.cpp`, `mods/coop/tribe_logic.h`, `mods/coop/tribe_debug.cpp`, and `mods/coop/fields.h` (`0fbe4926`), with unit tests in `tests/tribe_tests.cpp`.
- Switch: `tribe.hand_side`.
- Verification scope: C++ unit tests (`tests/tribe_tests.cpp`) + live SPORE-lab ON PASS (`out/lab/20261124-152417` `tribe_chief_hand`) and OFF-twin FAIL (`out/lab/20261124-161419` `tribe_chief_hand_off`).

## Verification
PASS: out/lab/20261124-152417 (tribe_chief_hand, 0 faults).
FAIL: out/lab/20261124-161419 (tribe_chief_hand_off: hand slot 1 != 2, side 1 != 0).

## History
- 2026-11-23: opened (fix/w66-frames, key frame review of the 0.7.16 final check, lab 20261122-194210 on 5376d388).
- 2026-11-24: released in 0.7.99.
