---
id: BUG-2093
title: adventure: fix 18 Galactic Adventures Play and Shared Editor bugs from Pass 2 spore-decomp audit (6 P0 softlocks/crashes/resurrections)
status: fixed
kind: crash
stage: Adventure
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (#278 P0 #4/#5, #302 P0 #2/#3/#4, #303 P0 #4, #278 P1 #28..#32, #302 P1 #15/#16/#18..#21, #311 P1 #3, #278 P2 #6, #302 P2 #5)
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: ee8840d2 9981f40c
tests: make test, make test-win, adventure_save, adventure_duo, adv_editor
signature: 0x00000085
docs:
related: BUG-2062, BUG-2063, BUG-2070, BUG-2085
---

## Report
Pass 2 deep cross-auditing uncovered 18 confirmed Galactic Adventures Play & Shared Editor bugs, including **6 P0** crash, softlock, self-destruction, and class-resurrection bugs:
- `#278 P0 #4`: Mind Meld (`0x49`) emitted `AB_POSSE_RECRUIT` before `AB_CHARM`, underflowing `cPosseSimulator::mnUncountedMembers` (`+0x1C -> -1`), permanently shrinking posse cap `3 -> 0` (softlocking Ally goals), leaking UI cards, and falsely crediting Goal Kind 5.
- `#278 P0 #5`: `AB_SOCIAL_SUCCESS` called `ApplyEvent` without `game::herd_of(target) != nullptr`, crashing at `0x00000085` on herdless/former-posse creatures.
- `#302 P0 #2`: `follower_apply_vehicles` updated `comb+0x38` without syncing `g_buildings[lser].hp`, creating a 4 Hz `PROP_DAMAGE` self-destruction loop on any hit vehicle.
- `#302 P0 #3`: Goal Kind 6 ("Bring X to Y" / Proximity Hold) ping-ponged infinite credit/uncredit between peers because `CheckGoalProgress` `case 6` uncredited when local avatar lacked the pair.
- `#302 P0 #4`: Unhooked `cScenarioData::RemoveClass` (`0x00F45480`) bypassed `DeleteMarker`, letting `reconcile_snapshot_native_now` Pass D resurrect deleted cast classes blank with stale markers.
- `#303 P0 #4`: Opening GA Esc menu (`state == 4`) while live under `pause_guard` dropped one-shot `ApplyOutcome` (permanent softlock), journal updates, respawns, and goal proposals.
- 10 P1 & 2 P2 bugs: Goal Kinds 1/4/5/6/9 double-credit & Give/Deliver ground duplicate; `h_MatchesBehaviorTarget` Guardrail #2 (`0x00C7D9B7` whitelisted, `0x00EC135F` NOT blindly whitelisted); `AB_POISON_DOT` deduplication, 0.25s `damageType = 7` tick, Charge `10.f` + `!is_baby`, `0x20` counter-charge stun; `PROP_EXPLODE` collateral blast echoes & armed-fuse `0x00F20810` hook; Shared Editor `CancelHistoryEntry` (`0x00F3BF50`) hook, `UndoRouter` `CancelOnly` on lease/act denials, Follower Ctrl+C/V paste transform & invalid-drop ghost marker cancellation, Planet Theme (`0x00F378E0`/`0x00F379C0`), Music (`0x00F339F0`), Clear Adventure (`0x00F44C70`), `apply_terraform_props_blob` parent `0x00B2CCCB` preservation, `h_SetCaptainAsset` non-history & `mbLockCaptain` guard, marker `mElevation (+0x220)` & cloned per-act data, `ScenarioMode_SwitchToEditMode` (`0x00EF1280`) Test Play exit sync, Adventure Title/Description/Tags (`cScenarioData +0x4C/+0x5C/+0x6C`), Guest party-difficulty scaling, and `guest_drive_actors` melee `damageType = 2`.

## Root cause
Missing `+0xE68` / `herd_of` / `state == 4` checks in GA Play, single-peer Goal Kind 6 credit tracking, un-updated vehicle HP cache, and unhooked `RemoveClass`, `CancelHistoryEntry`, `SwitchToEditMode`, theme/music/clear, and metadata paths in Shared Editor.

## Fix
Implemented all 18 fixes across `adventure.cpp`, `adventure_logic.h`, `adv_editor.cpp`, and `adv_editor_logic.h` (including Guest party-difficulty scaling and Host-in-Edit-Mode Test Play exit relay in `9981f40c`), with full regression unit tests in `tests/adventure_tests.cpp` and `tests/adv_editor_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live multi-instance lab runs `adventure_save`, `adv_editor` (`out/lab/20261224-151259`), and `adventure_duo` (`out/lab/20261224-152527`) (0 hook errors, 0 faults).
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 disassembly, C++ unit/sanitizer suites, and live multi-instance GA Play & Shared Editor lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `ee8840d2` and `9981f40c`.
- 2026-12-24: released in 0.8.12.
