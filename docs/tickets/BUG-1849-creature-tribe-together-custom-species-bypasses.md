---
id: BUG-1849
title: Creature, Tribe: Together custom species bypasses Brain 0 tier, breaks nest mating, and loses lobby choice on transient save names
status: open
kind: bug
stage: Creature, Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:57:30, 01:02:15, 02:45:10)
role: guest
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
In Together mode, guests could pick maxed Sporepedia creatures in Galaxy Menu at Brain 0, custom-species guests had no mate/Heart cursor at the nest, and choosing a creature in Galaxy Menu before loading Tribal Together reverted to host species with an English fallback toast.

## Root cause
(1) creations::cycle() skipped tier checks in modes::kMenu and apply_own_avatar() did not validate Brain 0 tier (and creation_part_summary returned ok = false outside g_es); (2) npc.cpp:629-632 exempted drama::mate() / (+0xB58 & 0x10) from g_kill only when creature_rivals::active(), killing custom-species guests' mates in Creature Together; (3) creations.cpp:4578-4585 late_tick() bound and cleared g_choice_unbound on transient 'SaveGame'/'snapshot.spo' before <Planet>.spo loaded.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
