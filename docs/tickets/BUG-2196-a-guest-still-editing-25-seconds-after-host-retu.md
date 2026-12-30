---
id: BUG-2196
title: A guest still editing 25 seconds after host return loses queued solo hunt and social events
status: open
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1422, BUG-1527, BUG-2016
---

## Report
Let a guest score a local kill or impression while the host is in the editor.
The guest starts editing before the host returns and stays there for another
minute. On rejoining the same world, the guest submits and forgets the stored
events. The host rejects the whole batch. The normal species table can then
overwrite the guest's progress.

## Root cause
mods/coop/coop.cpp:390-394,719-731 keeps the world through editor visits.
mods/coop/social.cpp:3403-3412 starts one return window on the host. The guest
cannot send until it has an avatar in Creature and the host is back (3470-3471).
send_solo clears the events after submitting them (3477-3501). host_solo checks
a global 25 second deadline at 3711-3717. The guest can spend the entire window
editing without any network failure. The three-second table hold in
social_logic.h:71-82 does not confirm acceptance.

## Fix
Open. Track returns for the specific guest and away period, with a bounded wait
that accounts for continued editing. Confirm acceptance before discarding the
guest batch. Keep deduplication, stale-world checks and handling of mixed versions.

## Verification
Compiled the host return transition, guest tick send gate, send_solo, host_solo
and current family/codec helpers with a fixed world and an in-memory delivery
adapter. A batch with one adult kill and one impression queued both entries at
2 and exactly 25 seconds. At 25.01 and 60 seconds the host queued zero, counted
one refusal, and the guest retained zero. This models editor timing. Check both
players' species cards in a live two-instance delayed editor return test.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
