---
id: BUG-1868
title: Creature: live shared_dna 1->0 flip zeroes guest wallets, away DNA unpaced on bar, own_progress has==0 wipes fresh Rivals DNA and revive debt still stalls bar
status: fixed
kind: bug
stage: Creature
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49, regressions of BUG-1848/BUG-1850)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, dna_own, own_progress_creature, rivals_creature
signature:
docs:
related:
---

## Report
Flipping all.shared_dna from Shared to Own Wallet during Editor/Load/Cell zeroed guest Creature wallets; guest away DNA advanced evolution bar unpaced; fresh Creature Rivals guests lost starter/early DNA on has==0 while Together own_progress newcomers inherited Brain-0 host progress; revive debt in own_progress::take_gain still froze evolution bar.

## Root cause
(1) dna.cpp:667-677 wrote host_now=0 into guest wallets outside active Creature avatar; (2) coop.cpp:659 paid g_dna_owed with dna_add_raw instead of dna_apply_own_wallet_gain and dna.cpp:636 skipped book_load() before observe(); (3) own_progress.cpp:897-909 reset unconditionally on rivals::active_in_stage() and only on brain_level>0 in Together; (4) own_progress.cpp:802-808 still dropped bar progress under revive debt instead of calling dna_set_and_bar.

## Fix
Guarded live shared_dna 1->0 transitions in mods/coop/dna.cpp so non-avatar states never write host_now=0 into guest wallets and loaded persisted books before observe(); applied guest away DNA via dna_apply_own_wallet_gain in mods/coop/coop.cpp; gated fresh has==0 resets properly across Rivals vs Together own_progress, called dna_set_and_bar under revive debt in mods/coop/own_progress.cpp, and synced 5-language tooltip text in mods/coop/i18n.h.

## Verification
- no-fail-run: verified directly in mods/coop/dna.cpp, mods/coop/coop.cpp, and mods/coop/own_progress.cpp on v0.8.8.5 (9901af49).
- PASS make test (incl. core_tests) and PASS dna_own, own_progress_creature, rivals_creature in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
