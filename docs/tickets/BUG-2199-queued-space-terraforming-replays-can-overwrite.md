---
id: BUG-2199
title: Paced Space replay can overwrite newer terraforming records and star or planet names
status: open
kind: desync
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: space_paced_replay.py (local source harness)
signature:
docs:
related: BUG-0883, BUG-1155, BUG-1736, BUG-1787, BUG-2143
---

## Report
In Space Together, let a host have five stored terraforming records and five custom names. Start
a catch-up replay to a guest. After the first batch, update a remaining planet and rename a
remaining star. Even with an empty transport backlog and ordered delivery, the guest can end up
with the old atmosphere and receive the old name last. This concerns the Space world replay
queue, separate from the shared city layout queue in BUG-2143.

## Root cause
* `mods/coop/spacecoop.cpp:2517-2529,2545-2561,2593-2606` copies names and planet values into
  per-peer queues. Lines 2608-2663 send up to four of each per tick. The queued values have
  no freshness check against the current cache at send time.
* A live `terra_rec_tick` (`spacecoop_terra.cpp:191-213`) sends the new record and updates the host
  cache. Likewise `spacecoop.cpp:2500-2512,3600-3638` updates a name and broadcasts it. Neither
  replaces an older queued copy. The next replay tick can send that older value last.
* `space_msg_world.cpp:39-46,223-254` processes these as ordinary updates. For a generated planet
  away from the guest, `spacecoop_terra.cpp:353-373,398-416` writes the last values. A stable host
  record does not trigger another live broadcast. Entering the star again may repair the record.

## Fix
Open. Queue keys per peer and resolve the latest retained value at send time, or invalidate the
pending copy when a newer live update supersedes it. Include the entity kind in the rename key.
Keep the pacing limits and world reset. Handle cache eviction explicitly so obsolete names or
planet values cannot be revived, and check the last queued item as well as the first.

## Verification
Local `out/review-main-c4c41e0d/modules/space/space_paced_replay.py` and `space_paced_replay.log`.
The C++ harness uses the production queue, cache, live sender, wire data and off-planet record
application. It stubs the transport, game record lookup and optional T-score callback. For names
it checks the last serialized name, without invoking the game UI.
* Draining first left the atmosphere at 0.75 and the last name at New, matching the host.
* Updating before the second batch delivered 0.75 then 0.25 and New then Old. The guest's
  atmosphere ended at 0.25. The host still held 0.75 and New. All twelve messages were delivered.

No game run. Verify that an off-planet guest sees the latest values and labels after a full drain.

## History
- 2026-12-29: Opened after reproducing stale paced world replay against main c4c41e0d.
