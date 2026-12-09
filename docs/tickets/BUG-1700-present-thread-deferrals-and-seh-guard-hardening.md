---
id: BUG-1700
title: "Thread Safety & SEH Hardening: Defer D3D/UTFWin calls out of Present (Space/Badges/Civ) and harden global guards in Tribe & SaveStrip"
status: open
kind: bug
stage: All
reported: 2026-12-09
source: Post-v0.8.7 Static Cluster Audit (Auditor 4 - Present/SEH safety cluster)
role: both
versions: 0.8.7
fixed_in:
branch:
commits:
tests: tests/core_tests.cpp
switch: none
signature:
docs:
related: BUG-1666, BUG-1668, BUG-1676
---

## Report
Static audit of `Present` (`SK_EV_FRAME`) call sites and Win32 SEH-protected hook scopes in v0.8.7 identified two safety clusters:
1. **[HIGH - HEAVY D3D/UTFWIN INSIDE `Present`] `mods/coop/spacecoop.cpp:3256, 3993-4245`, `mods/coop/space_badges.cpp:358`, `mods/coop/civ.cpp:1204, 3383, 3408`:** Heavy terrain/cutscene triggers, badge UI updates, and city wall/ornament rebuilds run synchronously inside `Present` (`SK_EV_FRAME`) instead of being deferred to the simulation thread via `coop::run_outside_frame`.
2. **[HIGH - SEH-UNSAFE GLOBAL GUARDS] `mods/coop/tribe.cpp:609-610, 777-867, 5023`, `mods/coop/savestrip.cpp:48-49, 286-316, 367-426`:** `g_spoof_player_tribe`, `g_bt_current_tribe`, `g_world_save_depth`, `g_world_save_hooks_ran`, and `avatar_herd_save_end()` are paired around native calls that can raise Win32 SEH exceptions (caught by outer handlers) without a `ScopedFlag` / SEH-safe cleanup or per-frame sanity reset, allowing the spoof or save-strip guard to stay stuck permanently for the rest of the session.

## Root cause
Direct invocation of simulation/UTFWin natives from `on_frame` and manual flag pair toggling without unwind/recovery guards.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from post-v0.8.7 static cluster audit.
