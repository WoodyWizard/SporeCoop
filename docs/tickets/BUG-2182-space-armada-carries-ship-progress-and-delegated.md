---
id: BUG-2182
title: Space Armada carries ship progress and delegated leadership into the next contract
status: open
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: armada_carry.py (local source harness)
signature:
docs:
related: BUG-1647, BUG-1814, BUG-2099, BUG-2177
---

## Report
Start a second Armada in the same session. Two players accept. Before the crew fights or the host
delegates this new wave, have a third player accept. The host can reject the third player because
ships appeared in a previous contract. If the previous contract instead ended while delegated,
the host can believe a guest is already running the new wave and skip sending START entirely.

## Root cause
* In `mods/coop/space_contracts.cpp:1452-1463` a live local wave sets `g_wave_ships`. Lines
  1390-1406 set `g_remote_armada_leader` for a delegated wave. A cancelled or expired contract can
  reach `finish()` without receiving the usual terminal guest report.
* Neither `finish()` (789-812) nor creation of the next offer (930-980) resets these fields.
  Expiry of the result display (1718-1721) replaces only `g`. Lines 993-1025 use those globals
  to decide whether this new contract has progressed. The host can reject an Accept while the guest
  can still see the button (1990-1998, 2081-2084).
* An old leader still on the same planet suppresses delegation of the **new ID** at lines
  1390-1432 until the timeout or a change of location. This happens before sending anything,
  independently of the delivery order in BUG-2177.

## Fix
Open. Give each new contract clean wave markers, pending launch state, delegation and timers.
Invalidate the old delegation on terminal transitions. Preserve the existing guards against
joining a genuinely started wave and keep deferred aborts for the previous raid intact. Do not
clear current progress merely because the host temporarily left a running wave.

## Verification
Local `out/review-main-c4c41e0d/modules/space/armada_carry.py` and `armada_carry.log`.
The harness runs real `finish`, `offer`, `accept`, acceptance policy and delegation code. It
stubs game access, rewards, notifications and transport. Each second offer has a distinct ID,
wave 1, zero ships and no local raid. Guests 1 and 2 are on site, guest 3 accepts before the tick.
* Cancellation before any wave gave a three-player crew and one START.
* Seeding the final local wave's observed-ship flag then finishing successfully gave two crew
  members and one START.
* Delegating, cancelling and offering again at the same target gave two crew members and zero
  new START messages. Guest 1 remained assigned from the preceding contract.

No game run. Add a two-contract regression including a real local wave, cancellation, and the
control that a genuinely running second wave still prevents additional sign-ups.

## History
- 2026-12-29: Opened after reproducing stale host wave state against main c4c41e0d.
