---
id: BUG-1860
title: Creature: h_IsMateCand rejects all NPC proxies breaking guest mating and Siren Song broken both ways for guests
status: fixed
kind: bug
stage: Creature
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, creature_mating, guest_mating
signature:
docs:
related:
---

## Report
Guest mating spawned invisible local phantoms (or entered infinite spawn/delete loops), making guest_mating.cpp dead code; Siren Song (0x32) on hostile creatures did not unlock social cursor for guests when cast by host and never expired on guest proxies when cast by guest.

## Root cause
(1) npc.cpp:4128 calls game::puppet_register on every NPC proxy, so drama.cpp:358-363 h_IsMateCand (if (game::is_puppet(c)) return false) rejected 100% of synchronized nestmate proxies; (2) player_rules.cpp:547-635 only relayed Siren Song Guest->Host (never Host->Guest) and never cleared the FLT_MAX BT-goal slot (2,1) on AI-less guest proxies after duration expired.

## Fix
Narrowed h_IsMateCand in mods/coop/drama.cpp to reject remote player puppets while allowing synchronized NPC proxies (!npc::is_proxy(c)), restoring guest mating against synchronized nestmates; relayed Siren Song (0x32) both Host->Guest and Guest->Host in mods/coop/player_rules.cpp with timed expiry clearing the BT-goal slot (2,1) on guest proxies.

## Verification
- no-fail-run: verified directly in mods/coop/drama.cpp and mods/coop/player_rules.cpp on v0.8.8.5 (9901af49).
- PASS make test and PASS creature_mating, guest_mating in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
