---
id: BUG-1974
title: Tribe: stale guest orders spend weapon and instrument abilities on unselected members
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Guest social and combat command audit after BUG-1561 and BUG-1683
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 6bb6f983
tests: tests/tribe_tests.cpp
switch: none (host command validation, tested on both revisions)
signature:
docs:
related: BUG-1561, BUG-1683, BUG-1864
---

## Report
A guest sends a weapon or instrument order for one selected member. If that member dies or
disappears before the host processes the order, a second, unselected member with the same
equipment can receive the order instead.

## Root cause
The guest already sends its resolved list of actors, including any valid shared survivors.
When the host rejected every ID in that list, it fell back to the whole eligible village.
Repeating an actor could also post its ability twice. A failed BT stimulus allocation still
incremented the host's play count and reported success.

## Fix
Keep only unique, still valid requested members. Preserve valid members in mixed lists and
the existing guest selection and shared-control rules. Count only a posted stimulus with
an assigned ability index. There is no wire format change.

## Verification
- FAIL before 6bb6f983 in an isolated host_social_play replay with mocked game calls.
  For slots 0 and 3, member 2 received a stimulus when member 1 was dead, missing, or the
  list was empty. A repeated member got two. A null stimulus counted as success.
- PASS after 6bb6f983 for all 14 replay cases, including normal and partially valid selections.
  The replay used synthetic citizens and game calls. It did not simulate real network delay.
- PASS tests/tribe_tests.cpp under ASan and UBSan. The committed tests cover an empty list,
  stale IDs, valid survivors, repeated IDs and distinct IDs resolving to the same actor.

## History
- 2026-12-19: reproduced with the native command handler in isolation, fixed in 6bb6f983.
- 2026-12-19: released in 0.8.9.
