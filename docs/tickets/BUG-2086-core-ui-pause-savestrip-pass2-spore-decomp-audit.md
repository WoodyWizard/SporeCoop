---
id: BUG-2086
title: core, ui: fix 21 Core, SaveStrip, PauseGuard, Effects, FOV, Audio, and UI bugs from Pass 2 spore-decomp audit
status: fixed
kind: crash
stage: All
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (VA-P0-01, VA-P0-02, VA-P0-04, #303 P0 #2, VA-P1-02, VA-P1-03, VA-P1-05, #303 P1 #1/#2/#3/#5/#7/#8/#10, VA-P2-01, VA-P2-02, VA-P2-04, #303 P2 #1/#4, #316 P2 #5)
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: bc3d29ad 75471767 5ff0f711
tests: make test, make test-win, editor_depth, cell_coop, creature, tribe_coop, civ_coop, space_coop, adventure_duo
signature: 0x00420065
docs:
related: BUG-0270, BUG-0956, BUG-1602, BUG-1821, BUG-1985, BUG-2034, BUG-2079
---

## Report
Pass 2 deep cross-auditing of SporeCoop `0.8.11` against `NoahBPeterson/spore-decomp` and retail `SporebinEP1/SporeApp.exe` (`dc04aee5`) uncovered 21 confirmed Core, SaveStrip, PauseGuard, Memory, Effects, FOV, Audio, and UI bugs (including 4 P0 crashes/UAFs):
- `VA-P0-01`: `savestrip.cpp` kept mixed `own_kind_herd` entries while stripping individual `g_ours` members, baking nulls into `cHerd::mHerd` (`+0x40`) and crashing on frame 1 of `cHerd::Update`.
- `VA-P0-02`: `pause_guard.cpp` live `cCommunityEditor` guards missed raw `mpSelectedObject (+0xC4)`, `+0x278`, pre-existing vectors `+0x130/+0x144/+0x1DC/+0x1F0`, and Tribal Village Planner (`modes::kTribe`, `kTribeType`, `mpHut +0x368`, `mTools +0x36C`, `mSocialTools +0x380`, `mAbandoned +0x556`).
- `VA-P0-04`: `pause_guard::safe_close_comm` called `OnShutdown0` without `ReleaseSelected(ev)` or deactivating `cSPUISpaceTrading`, leaving `cm+0x20` non-null (30 Hz loop, dead-city UAF, permanent `IsCommScreenActive()` lockout).
- `#303 P0 #2`: `coop_ui.cpp::game_modal()` walked `wm+0x82C` via `sui::parent()` (`vt+0x10`) before `hover_guard`, hitting destroyed modal vtable `0x013EB92C` (`0x00420065` stack pivot).
- Additional P1/P2 findings: `effects.cpp` un-refcounted deferred `fx`/`creature` pointers, missing `!g_in_relay` recursion guard, and Cell foreground-group filtering (`c+0x35C == g+0x40FC`); `pause_guard` Planner-to-Editor `Deactivate(1, 1)` suppressed-pause leak, `0x00F18F66` in `effective_pause_count()` (Guardrail #1: `0x00F18F76` NOT whitelisted), GA tail-call `0x00EF8AD9` (`0x00EF9FBE`/`0x00EFA04B`/`0x00EFBB33`), and `ScopedSuppressedResume` for `civ.cpp` `h_CityListener`; `gamefixes.cpp` mid-frame `VirtualFree` invalidation for `ReadRegionScope` and `cCityMusicEditor::SetVisibility` (`0x00EA0010`) null `mpObjectCollection` audio-duck lock; `game.cpp` combat-music `--mField24` underflow guard + `WORLD_STATE("game.combat_music")` residual checker + `current_own_damage_type()`; `fov.cpp` cutscene `cViewer::Copy` / `SetAspectRatio` compounding; `coop_ui.cpp` modal occlusion in `locked_click_tick`/`locked_edit_tick` and 60 FPS `g_chat_wrap` reset; `coop.cpp` `any_planner_open()` overlay check; `party_difficulty.cpp` Space Rivals GA suppression; `hud_portrait.cpp` full Creature HUD refresh (`UpdateAfterEditor`); `editor_depth.cpp` input/manipulator/drag-loss guards.

## Root cause
Assumptions around herd compaction, `cCommunityEditor` raw pointers, `cCommManager::ReleaseSelected`, `wm+0x82C` modal liveness, `VirtualFree` cache invalidation, `cViewer::Copy` FOV re-application, `cCityMusicEditor` null layouts, and `pause_guard` return-VA pairing drifted from retail EP1 behavior.

## Fix
1. Compaction of stripped `g_ours` members out of kept `cHerd::mHerd` vectors and `cHerd::Read` null-compaction backstop in `mods/coop/savestrip.cpp`.
2. Full `cCommunityEditor` pointer/vector/Tribe Planner tracking, `cCommManager` `ReleaseSelected` + `cSPUISpaceTrading` teardown, `Deactivate(1,1)` reconciliation, Guardrail #1 `0x00F18F66`/`0x00EF8AD9` fix, and `ScopedSuppressedResume` RAII helper in `mods/coop/pause_guard.{h,cpp}` and `mods/coop/pause_guard_rt.h` (wired into `mods/coop/civ.cpp` in `75471767`).
3. Exported `gamefixes::modal_alive()` to guard `coop_ui.cpp::game_modal()`, hooked `VirtualFree` to invalidate `ReadRegionScope`, and guarded `cCityMusicEditor::SetVisibility` (`0x00EA0010`) in `mods/coop/gamefixes.{h,cpp}`.
4. Hardened `effects.cpp`, `fov.cpp`, `game.cpp` (including `WORLD_STATE("game.combat_music")` residual check in `5ff0f711`), `coop.cpp`, `coop_ui.cpp`, `party_difficulty.cpp`, `hud_portrait.cpp`, and `editor_depth.cpp`, with full regression unit tests in `tests/core_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites including ASan/UBSan/TSan/fuzz/lint/symbols), `make test-win`, `make release-dry`, and 16 live multi-instance Spore lab scenarios across `out/lab/20261224-151259`, `out/lab/20261224-152143`, and `out/lab/20261224-152527` (0 hook errors, 0 swap-guard warnings, 0 residual warnings, 0 faults).
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 `SporeApp.exe` (`dc04aee5`) disassembly, C++ unit/sanitizer suites, and live multi-instance Spore lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `bc3d29ad`, `75471767`, and `5ff0f711`.
- 2026-12-24: released in 0.8.12.
