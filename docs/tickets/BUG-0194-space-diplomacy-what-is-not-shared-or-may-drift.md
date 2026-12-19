---
id: BUG-0194
title: Space diplomacy: what is not shared or may drift (space_diplomacy.cpp)
status: open
kind: feature
stage: Space
reported: 2026-10-27
source: docs/known-issues.md (ticket backfilled 2026-10-27)
role: both
versions: 0.7.2.4 (main) and earlier
fixed_in:
branch:
commits:
tests: space_diplomacy, space_diplo_away, rivals_space
signature:
docs:
related: BUG-0544, BUG-1550, BUG-1627, BUG-1667, BUG-1786, BUG-1881
---

## Report
* In Together, independently generated events can still be counted twice if both simulations
  cause the same change outside the local-only event list. Compare the host's event totals
  before and after simultaneous AI attacks.
* A newly created empire can have different political IDs on the two copies. Test an uplift
  after joining and inspect the diplomacy unknown counter. First-contact names may differ
  while local creations are being resolved.
* The automated diplomacy path calls game functions for gifts, alliance, war and peace.
  A full click-through of the native communication screen is still unverified.

## Root cause
apply_event and apply_state look up the numeric political ID. They skip an unknown empire.
The host's periodic table can repair a divergent guest entry but cannot remove a duplicate
already recorded on the host.

## Fix
The host sends NPC species keys and replays them on resync. BUG-0544 keeps diplomacy changes
while away from Space. BUG-1667 covers NPC actions including star ownership and trade routes.
Shared diplomacy is disabled for Rivals. BUG-1550 tested that separation in rivals_space.

## Verification
- PASS in out/lab/20261219-144213. space_diplomacy exercised first contact, gifts, war, peace,
  resync and rejoin with matching initial political IDs. Both games reported zero faults.
- The fixture had existing NPC empires. It does not establish behavior after an uplift.

## History
- 2026-10-27: first recorded in docs/known-issues.md.
- 2026-10-27: ticket backfilled from docs/known-issues.md (every entry carries its ticket id, CLAUDE.md 1).
- 2026-11-04 (fix/w42-space-play): found and fixed a drift players meet: a guest's diplomacy while the host is
  in an editor from Space was lost on both copies (BUG-0544, diplomacy.keep_away, test space_diplo_away). Checked
  without a change: play_space.py on the `space` fixture makes no diplomacy at all (host table "0 empires" all run
  long, lab 20261103-012624), so the "both copies' AI raise the same event" double count was not seen; a guest's hit
  on a mirror of a host NPC ship is not applied locally (squadron.cpp returns 0), and the mirror's death goes
  through TakeDamage with pol -1 and no attacker, so that path does not count twice. Still open from this list:
  names and species per copy; the possible double count of AI events on the host (not seen); empires born after
  the join; the comm screen is not clicked; rivals mode not tested here. Also noted: with 3+ players the host
  relays a guest's change before applying it, so a host table sent in between could undo it on the third player
  for up to 20 s (the host now sends no table while partners' changes wait; not tested with 3 players).
- 2026-12-19: reviewed current game code and regression coverage. Narrowed the remaining scope.
