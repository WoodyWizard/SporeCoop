---
id: BUG-2079
title: core: fix 12 engine-level bugs from spore-decomp audit (PauseGuard, SaveStrip, ObjPin, hover_guard, 9-slice, bool ABI)
status: fixed
kind: bug
stage: All
reported: 2026-12-23
source: spore-decomp cross-audit (P0-01, P0-04, P1-01..P1-07, P2-01, P2-03, P2-09)
role: both
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: 155127d2 323e4f1c
tests: make test
signature:
docs:
related: BUG-0270, BUG-0521, BUG-0874, BUG-1021, BUG-2034
---

## Report
Cross-auditing SporeCoop against `NoahBPeterson/spore-decomp` and retail `SporebinEP1/SporeApp.exe` (`dc04aee5`) uncovered 12 confirmed Core / Pause / SaveStrip / UI / ABI bugs:
- `P0-01`: `savestrip.cpp` read `cGameBehaviorManager` list at wrong offset instead of subobject `+0x20`.
- `P0-04`: `gamefixes.cpp` `ObjPin` lacked proper refcount pinning (`vt[0]/vt[1]`).
- `P1-01` & `P1-03`: `pause_guard` suppressed `kReasonTutorial` (`0x064BEB65`) and `kReasonModalDialog` (`0x04BF38A9`) without hooking `cGameTimeManager::GetPauseCount`, permanently locking `P`/`~` hotkeys (`cGameInputManager+0x110`), leaking suppressed counts in Tribe/Civ teardown, and leaking Tribe hotkeys through modal dialogs.
- `P1-02`: `pause_guard` missed 37 non-critical `kReasonGameplay` (`0x04BF38A7`) UI pause callers (Timeline, BanningContent, SubModeMovie, stage modals) and conditional `DecPauseGate` leaks (`cCityInputStrategy::HandleMessage` and GA progress bar).
- `P1-04`: `savestrip.cpp` `h_SaveGame` treated internal `L"snapshot.spo"` (`flag == 0`) writes as full campaign saves.
- `P1-05`: `gamefixes.cpp` `hover_guard` (`BUG-0270`) zeroed `+0x82C/+0x830` directly, orphaning queued modals in `mModalWindowQueue` (`+0x81C`).
- `P1-06`, `P1-07`, `P2-09`: AL-only `bool` returns (`StopEffectFromPools`, `PreInit`, `AppSysInit`, `SporeApp::Init`/`Shutdown`, `Canvas::Tick`, `Terrain::cTerrainSphere::RemoveStamp`) were declared as `int` or `void`, leaving dirty upper 24 bits of `EAX` or clobbering `AL`.
- `P2-01`: `sui.cpp` `std_drawable_9slice` left `mScalingType` (`+0x30`) at `1` (uniform stretch) instead of `2` (`BltEdgeStretch`).
- `P2-03`: `game.cpp` `play_death` omitted resetting creature alpha (`+0xB7C = 1.0f` and `mpAnimCreature+0x80 = 1.0f`), leaving stealthed dying NPC proxies permanently translucent.

## Root cause
Engine struct layouts, `AL`-only 1-byte `bool` ABI returns, pause refcount queries (`GetPauseCount`), and `PopModal`/`SaveGame` flag semantics differed from earlier reverse-engineered assumptions.

## Fix
1. Wave 1 (`155127d2`): Fixed `cGameBehaviorManager` subobject `+0x20` traversal in `mods/coop/savestrip.cpp` (`P0-01`) and `ObjPin` refcount management in `mods/coop/gamefixes.cpp` (`P0-04`).
2. Wave 2 (`323e4f1c`):
   - Hooked `Simulator::cGameTimeManager::GetPauseCount` (`0x00B321E0`) and `cCityInputStrategy::HandleMessage` (`H->rebase(0x00CF56A0u)`) in `mods/coop/pause_guard.{h,cpp}` with full EP1 return-VA classification of all 53 `0x04BF38A7` call sites (`P1-01`, `P1-02`, `P1-03`).
   - Updated `h_SaveGame` in `mods/coop/savestrip.cpp` to take `uint8_t flag` and exclude `flag == 0` / `snapshot.spo` from campaign-save hooks (`P1-04`).
   - Updated `hover_guard` in `mods/coop/gamefixes.cpp` to unlink dead listed modals and delegate to `g_popmodal_orig` (`P1-05`).
   - Changed `StopFx_t`/`h_StopFx` (`mods/coop/game.cpp`), `PreInit`/`Init`/`Shutdown`/`Canvas::Tick` (`sporekit/gamehooks.cpp`), and `RemoveFn`/`h_Remove` (`mods/coop/terrain_diag.cpp`) to return `bool` (`P1-06`, `P1-07`, `P2-09`).
   - Set `*(int*)(d + 0x30) = 2` in `mods/coop/sui.cpp` (`P2-01`) and reset `+0xB7C` / `mpAnimCreature+0x80` to `1.0f` in `mods/coop/game.cpp::play_death` (`P2-03`).
   - Added unit tests in `tests/core_tests.cpp`.

## Verification
PASS: `make test` (all 10 suites including `core_tests`, ASan/UBSan/TSan, and Windows `-Werror` build) plus live 7-stage lab verification `out/lab/20261223-203616` and `out/lab/20261223-204323` (0 faults across all 7 stages).
no-fail-run: engine-internal audit fixes verified against retail EP1 `SporeApp.exe` (`dc04aee5`) disassembly, unit tests in `tests/core_tests.cpp`, and live multi-instance smoke runs.

## History
- 2026-12-23: identified via spore-decomp audit and fixed in `155127d2` (Wave 1) and `323e4f1c` (Wave 2).
- 2026-12-23: released in 0.8.11.
