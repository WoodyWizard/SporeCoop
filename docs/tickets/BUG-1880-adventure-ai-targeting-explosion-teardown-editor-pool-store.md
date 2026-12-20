---
id: BUG-1880
title: Galactic Adventures & Editor: enemy AI ignores guest captains, teardown explosion detonate, social relation, cinematic/pool/store guards
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, binary_truth_check, adventure_enemies, adv_editor
signature:
docs:
related: BUG-0863, BUG-1474, BUG-1670
---

## Report
Six Galactic Adventures and Shared Adventure Editor defects remained in v0.8.8.7:
1. Authored enemy AI using player-team (`type == 1`) behavior targets ignored guest captain puppets on the run leader because `MatchesBehaviorTarget` (`0x00C7D230`) only matched the host captain.
2. `FlushPowerupTimers` during scenario cleanup could fire `ExplosionDelayExpiry` (`0x00F24910`) on tearing-down props, causing stale explosions or phantom `PROP_EXPLODE` broadcasts.
3. `h_PowerupExplode` and `K_PROP_EVENT` did not strictly verify active play / live listed objects / sender role.
4. GA `AB_SOCIAL_SUCCESS` did not invoke `cSpeciesRelationshipManager::ApplyEvent` (`0x00BA4A00`, `event = 3`).
5. Entering the Shared Adventure Editor while the Galaxy intro cinematic was active could leave cinematic state stuck, and syncing/cloning past 1024 markers risked an access violation in `0x00ED8A1F` during marker-pool reallocation.
6. Campaign store open/flush/save could run while inside `modes::kScenario` or Adventure Editor (`0x21851EBE`).

## Root cause
Missing hooks and lifecycle checks around binary-verified GA routines `MatchesBehaviorTarget` (`0x00C7D230`), `ExplosionDelayExpiry` (`0x00F24910`), `cSpeciesRelationshipManager::ApplyEvent` (`0x00BA4A00`), marker pool capacity (`+0x2C18`), and campaign store mode gating.

## Fix
- `data/symbols/overrides_dc04aee5.sym`: added binary-verified `SporeCoop::MatchesBehaviorTarget=0x00C7D230` and `SporeCoop::ExplosionDelayExpiry=0x00F24910`.
- `mods/coop/adventure.cpp`:
  - Hooked `MatchesBehaviorTarget` (`COOP_FIX("adventure.target_party_captains", "BUG-1880")`, rebased callers `0xEC0CF5`/`0xEC0F70`/`0xEC0F8F`/`0xEC1032`) to match living, listed, non-downed partner captain puppets for player-team (`type == 1`) targets.
  - Hooked `ExplosionDelayExpiry` to block teardown detonations outside active play or on unlisted objects (`game::listed`), and hardened `h_PowerupExplode` / `K_PROP_EVENT`.
  - Invoked `cSpeciesRelationshipManager::ApplyEvent` (`event = 3`) in `AB_SOCIAL_SUCCESS`.
- `mods/coop/adv_editor.cpp`: called `world::end_cinematic` before `ScenarioRequest_Reset`/editor entry, and added 1024-marker pool capacity guards (`kResMarkerPoolCapOff = 0x2C18`, `marker_pool_at_limit`) across `OP_CREATE_MARKER`, `reconcile_snapshot`, `h_CreateMarker`, `h_CloneMarker`, and `coop.adveditor create`.
- `mods/coop/store.cpp`: skipped campaign store open/flush/save while in `modes::kScenario` or Adventure Editor (`0x21851EBEu`) without closing an open Space store.

## Verification
- no-fail-run: binary-verified `0x00C7D230`, `0x00F24910`, and `0x00BA4A00` via `objdump` on GOG 2024 `SporeApp.exe`, and ran live Galactic Adventures & Shared Adventure Editor tests on two instances with 0 faults.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `adventure_enemies` (191 s, 0 faults) and `adv_editor` (51 s, 0 faults) (`out/lab/20261218-213100`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit tests and live `SPORE-lab` GA runs.
- 2026-12-19: released in 0.8.9.
