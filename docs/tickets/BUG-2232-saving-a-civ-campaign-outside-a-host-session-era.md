---
id: BUG-2232
title: Saving a Civ campaign outside a host session erases persisted rival nation claims
status: open
kind: bug
stage: Civ
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1581, BUG-2005
---

## Report
Save a Civ Rivals campaign with a guest's nation, start a fresh session in the same campaign without
hosting, and save while still in Civilization. The next host reload loses the guest's claim, capital and
specialty selection and the linked owner marker.

## Root cause
mods/coop/savestrip.cpp:421-428 dispatches ordinary campaign saves. store.cpp:406 and player_store.h:856-879
exclude clients but allow Role::None. In civ_rivals.cpp:2294-2335 load_saved_nations_from_store requires a
host, while save_nations_to_store accepts a cold empty cache during kCiv whenever the old store has a
record. It encodes zero rows and removes the owner markers.

## Fix
Open. Only replace the persisted claims when this cache has authority to publish for the verified store.
Preserve uninitialized or unavailable state, distinguish an intentional empty snapshot, and retain the host
Save & Quit path after the mode change.

## Verification
Local portable probe civ_claims.py on c4c41e0d compiled the production load, save and mark_owners callbacks,
NationMemory codec and StoreHost. It seeded one guest claim plus marker and replayed the same snapshot with
a cold cache and kCiv. A host reload retained both, a client save was skipped, and a solo save succeeded
with zero claims and no marker after parse. Session, mode and disk were stand-ins. No game run.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
