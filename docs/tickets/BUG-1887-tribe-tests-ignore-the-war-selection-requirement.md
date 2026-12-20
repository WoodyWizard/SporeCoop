---
id: BUG-1887
title: Tribe tests ignore the War selection requirement and post-hunt gift cooldown
status: fixed
kind: test
stage: Tribe
reported: 2026-12-19
source: Lab regressions following BUG-1776 and BUG-1810
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 0e4e1ba7
tests: tribe_coop, rivals_tribe_polish
switch: none (test setup only)
signature:
docs:
related: BUG-1776, BUG-1810
---

## Report
Two Tribe scenarios reported a broken gift and a missing War raid despite the expected combat restrictions.

## Root cause
The host game log records a combat cooldown after the hunt. The scenario treated a submitted request as a completed transfer. The War check ran without a selected living attacker and received action 0.

## Fix
The gift test retries only while the host still shows the giver as owner and reports the combat restriction. It still checks ownership on both machines, deselection and the notice. The food-mat test selects a citizen for Neutral and War, and checks War without a selection separately.

## Verification
- FAIL in `out/lab/20261219-121916` on both scenarios. The same failures occurred in `20261218-213745` and `20261218-213342`.
- PASS in `out/lab/20261219-122158` on both scenarios with zero host and guest faults. Neutral returned -1, empty War returned 0 and selected War returned 33. The gift succeeded on its first attempt in this run.

## History
- 2026-12-19 Opened, reproduced and fixed.
- 2026-12-19: released in 0.8.9.
