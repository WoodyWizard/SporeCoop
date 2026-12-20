---
id: BUG-1977
title: Space: a delayed defense report can complete a different raid on the same colony
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Follow-up to BUG-0197 and BUG-1736
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: a00f7b8b, ffa98afe, b6beca4c
tests: tests/space_tests.cpp, tests/wire_tests.cpp, space_allies
switch: allies.defended_raid
signature:
docs:
related: BUG-0197, BUG-0136, BUG-1736
---

## Report
A helper's queued victory could finish a replacement raid at the same colony while the
owner was away from Space. An expired report could also award a win on return.

## Root cause
The defense queue stored the planet and world. It did not retain the mission that was
advertised when the reply arrived. The five-minute expiry check ran after SetState.

## Fix
Keep the advertised mission identity and serial alongside its world. Before marking the
raid defended, compare the live mission with the queued identity, check the age and confirm
that shared defense is still allowed. K_RAIDS appends one optional announcement number
per planet. The helper remembers that number when starting its local fight and echoes it
in K_DEFENDED. A late reply from a newer peer cannot match a replacement raid.
Old peers omit the number. The local checks still apply, but a reply from an old peer
first received after another raid was advertised cannot distinguish the two raids.

## Verification
- FAIL in out/dec19d/space/defense_before.log. A native ASan/UBSan replay of the original
  flush_pending_defended with simulated mission objects counted a different mission, a reused
  address, an expired report and a report after switching to Rivals as victories.
- PASS in out/dec19d/space/defense_after.log. Only the original raid completed.
- PASS in out/dec19d/space/space_tests.log. Native Space tests include the time boundary
  and world change. The delayed race was simulated outside the game.
- PASS in out/dec19d/space/wire_tests.log and raid_compat.log. The legacy and new
  payloads decoded in both directions. A numbered reply matched only its own announcement.
- PASS in out/lab/20261219-183154 (`space_allies`, 124 s, 0 faults) with `space 1.12` manifest
  locked and per-planet `helper_announcements` map (`b6beca4c`).

## History
- 2026-12-19: opened and patched in a00f7b8b.
- 2026-12-19: added optional raid numbers in ffa98afe.
- 2026-12-19: keyed `helper_announcements` per planet, locked `space 1.12` in `messages.def`/`messages.lock`, and verified live in `out/lab/20261219-183154` (`b6beca4c`).
- 2026-12-19: released in 0.8.9.
