---
id: BUG-1849
title: Creature, Tribe: Together custom species bypasses Brain 0 tier, breaks nest mating, and loses lobby choice on transient save names
status: fixed
kind: bug
stage: Creature, Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:57:30, 01:02:15, 02:45:10)
role: guest
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: make test, creature_mating, rivals_creature
signature:
docs:
related:
---

## Report
In Together mode, guests could pick maxed Sporepedia creatures in Galaxy Menu at Brain 0, custom-species guests had no mate/Heart cursor at the nest, and choosing a creature in Galaxy Menu before loading Tribal Together reverted to host species with an English fallback toast.

## Root cause
(1) creations::cycle() skipped tier checks in modes::kMenu and apply_own_avatar() did not validate Brain 0 tier (and creation_part_summary returned ok = false outside g_es); (2) npc.cpp:629-632 exempted drama::mate() / (+0xB58 & 0x10) from g_kill only when creature_rivals::active(), killing custom-species guests' mates in Creature Together; (3) creations.cpp:4578-4585 late_tick() bound and cleared g_choice_unbound on transient 'SaveGame'/'snapshot.spo' before <Planet>.spo loaded.

## Fix
Exempted drama::mate() and (+0xB58 & 0x10) from g_kill in Creature Together; guarded creations::late_tick() binding of g_choice_unbound on world_name::is_planet(modes::current_world_name()); enforced Brain 0 tier validation in late_tick() and apply_own_avatar() with records_from_game() and live cSpeciesProfile stat fallback.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4).
- PASS make test and PASS creature_mating, rivals_creature in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
