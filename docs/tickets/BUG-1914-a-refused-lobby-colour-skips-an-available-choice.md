---
id: BUG-1914
title: A refused lobby colour skips an available choice after reconnect
status: fixed
kind: bug
stage: All
reported: 2026-12-19
source: Rejoining the lobby after the palette refusal in BUG-1913
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 54ea0f5e
tests: ui
switch: find.color_try_reset
signature:
docs:
related: BUG-0764, BUG-1913
---

## Report
A green guest tried orange while it belonged to the host and was refused. The guest
left. The host switched to pink. On rejoining in green, the guest's first click
skipped the now available orange and selected purple. Both lobbies showed purple.

## Root cause
The next-colour handler kept the last attempted index in a function static. The refusal
must advance the next click in the same lobby, but a session change did not reset it.

## Fix
Register the refused index with the session lifecycle. Preserve the current preference
and advance past refusals within the same session. Clear only the rejected choice on
session end. Exercise both behaviours with the real lobby button.

## Verification
- FAIL in out/lab/20261219-124845. Orange was refused, the guest returned in green,
  and both games showed FFB07CFF (purple) after the first click.
- PASS in out/lab/20261219-125311. Both games showed FFFF9030 (orange) after reconnect.
  The earlier same-session pink refusal still advanced to green. Both had zero faults.

## History
- 2026-12-19: opened, corrected in 54ea0f5e and verified.
- 2026-12-19: released in 0.8.9.
