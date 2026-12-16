---
id: BUG-1850
title: Creature: own-wallet DNA double-taxed by pace, locked mid-session, timeline jumps on Tribe entry, and 200% difficulty skips puppet/DOT hits
status: open
kind: bug
stage: Creature, Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:10:36, 02:10:00, 02:41:31)
role: both
versions: 0.8.8.4
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
In 3-player Own Wallet mode guests starved for DNA and host could not toggle DNA pace/wallet mid-session; consequence timeline jumped on entering Tribe; 200% party difficulty felt wildly inconsistent.

## Root cause
(1) settings_core.h:115,118 marked all.dna_pace and all.shared_dna Scope::Session; (2) dna.cpp:135-145 applied 1/N pace_div to spendable personal wallet DNA when all.shared_dna == 0, npc.cpp:4986-4996 dropped DOT/Editor kill credit, and dna.cpp:583 lacked Feature::opened; (3) history.cpp:292-301 credited SpeciesGoal_Update trait chunks only to host and history.cpp:401-418 omitted guest's Cell card (+0x10FC); (4) npc.cpp:5269-5416 missed game::is_puppet(attacker) as Side::Player, missed null-attacker NPC DOT hits, lacked Creature Epic cap, skipped guest scaling during local_play(), and logged raw damage instead of d.damage.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
