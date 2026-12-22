---
id: BUG-2026
title: Creature: prevent 1/2 instant social wins, smooth social meter fill, harden Revive buffer/F9 status/knockout pose, block accidental editor auto-entry and filter cinematic blackout effects
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 6c6ea6b2, 0be70679
tests: tests/social_tests.cpp, tests/revive_tests.cpp, social_sing
switch: none (social/revive/vote/effects guards)
signature:
docs:
related:
---

## Report
In Creature Stage co-op, higher-level Guests could one-shot 2-round social encounters on round `1/2`, the social meter arc snapped to full in 1 frame instead of smoothly filling, and timed-out prompts immediately triggered the next prompt with zero gap. In Revive/Teamplay, revived players had too brief a survival buffer (2 s / 40% HP), knocked-out creatures stood upright instead of collapsing, F9 reported `"rescue ready"` even when the partner was out of range or in the Editor, and dying outright gave no explanation. Partner cinematic screen-fade effects also leaked across players.

## Root cause
1. `social.cpp` (`host_act`) added uncapped points on round 0, `meter_push_arc()` set `a_MeterBar(..., 1.0f)` and `a_MeterEndStep` immediately, and `host_prompt_tick()` set `g.next_at = now` on timeout.
2. `revive_logic.h` used `kProtectS = 2.0` / `kUpHealth = 0.4f`; `revive.cpp` never played/held a collapsed pose (`0xF14FAA46`) on knockout or explained skipped knockouts; `teamplay.cpp` ignored partner distance and Editor status when formatting F9 rescue readiness.
3. `effects.cpp` (`process_world`) relayed pool-5 world effects created during `world::cinematic_playing()`.

## Fix
- Added `min_social_rounds_to_win`, `apply_social_round_score`, `meter_anim_t`, `kMeterFillS = 0.9`, and `kPromptTimeoutGapS = 0.8` in `mods/coop/social_logic.h` and wired them in `mods/coop/social.cpp` (preventing `1/2` instant wins, smoothly animating `a_MeterBar` 0 -> 1 over ~0.9 s before `a_MeterEndStep`, and enforcing >= 0.8 s after prompt timeout).
- Raised `kProtectS` to `4.5` s and `kUpHealth` to `0.55f` in `mods/coop/revive_logic.h` and added `rescue_readiness()`.
- Added safe collapsed pose handling (`0xF14FAA46` + `game::hold_pose` + `game::idle_refresh` cleanup) and throttled unavailable-rescue notices (`"Rescue unavailable: partner too far"` / `"Rescue unavailable: partner in editor"`) in `mods/coop/revive.cpp`.
- Updated `mods/coop/teamplay.cpp` F9 status to report real rescue readiness (`"partner too far"` / `"partner in editor"` / `"ready"`).
- Filtered pool-5 world effects created while `world::cinematic_playing()` in `mods/coop/effects.cpp` (exempting `crg_seamonster_attack` `0x8A71529C`).
- Added unit tests in `tests/social_tests.cpp` and `tests/revive_tests.cpp`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (00:35:43-01:58:24) + unit & live lab verification
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `social_tests` & `revive_tests` under ASan/UBSan): PASS
- Live SPORE-lab PASS: `20261222-125529` (`social_sing`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 6c6ea6b2, 0be70679; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
