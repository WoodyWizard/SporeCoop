---
id: BUG-1850
title: Creature: own-wallet DNA double-taxed by pace, locked mid-session, timeline jumps on Tribe entry, and 200% difficulty skips puppet/DOT hits
status: fixed
kind: bug
stage: Creature, Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:10:36, 02:10:00, 02:41:31)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3, 5a1c217e
tests: tests/validate_tests.cpp, tests/party_tests.cpp, dna_own, party_difficulty
signature:
docs:
related:
---

## Report
In 3-player Own Wallet mode guests starved for DNA and host could not toggle DNA pace/wallet mid-session; consequence timeline jumped on entering Tribe; 200% party difficulty felt wildly inconsistent.

## Root cause
(1) settings_core.h:115,118 marked all.dna_pace and all.shared_dna Scope::Session; (2) dna.cpp:135-145 applied 1/N pace_div to spendable personal wallet DNA when all.shared_dna == 0, npc.cpp:4986-4996 dropped DOT/Editor kill credit, and dna.cpp:583 lacked Feature::opened; (3) history.cpp:292-301 credited SpeciesGoal_Update trait chunks only to host and history.cpp:401-418 omitted guest's Cell card (+0x10FC); (4) npc.cpp:5269-5416 missed game::is_puppet(attacker) as Side::Player, missed null-attacker NPC DOT hits, lacked Creature Epic cap, skipped guest scaling during local_play(), and logged raw damage instead of d.damage.

## Fix
Promoted all.dna_pace and own-wallet/shared flips of all.shared_dna (0 <-> 1) to Scope::Live across settings_core.h, settings.cpp, and coop_ui.cpp; paced only evolution_bar (not spendable personal wallet DNA) in Own Wallet mode and wired dna.cpp Feature::opened; added 5 s last-attacker tracking for DOT/Editor kill credit; shared SpeciesGoal_Update trait deltas in Together and lent Guest Cell card in history.cpp; treated game::is_puppet(attacker) as Side::Player, attributed NPC DOT hits, capped Creature Epic scaling at 1.25x, enabled Guest away-local-play scaling, and logged scaled d.damage.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4).
- PASS make test (tests/validate_tests.cpp, tests/party_tests.cpp) and PASS dna_own, party_difficulty in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3, 5a1c217e and verified for 0.8.8.5.
