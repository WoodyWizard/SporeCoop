---
id: BUG-2258
title: Creature revive: fix KO collapse loop, NoPartner F9 readiness, and revive/rescue range and counters
status: fixed
kind: bug
stage: Creature
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16 (c292c598)
fixed_in: 0.8.17
branch: fix-0817-effects-world
commits: 1ef9c044
tests: tests/revive_tests.cpp
switch: revive.down_pose_once
signature:
docs:
related: BUG-1472, BUG-1808, BUG-2026
---

## Report
Four related Creature revive/teamplay issues appeared in playthrough audit `yZVymRQZivs`:
1. (W2-06) A knocked-out creature stood back up with a groan and collapsed again every 2.5 s while lying downed.
2. (W2-43) When no partner was connected (`1/2` players after partner disconnect), the F9 HUD reported `"partner too far"` instead of `"no partner"`.
3. (W2-08) `teamplay::status()` checked Pack Rescue readiness against KO Revive's 60 m range (`kRescuePartnerMaxM`) while Pack Rescue only triggers within 15 m (`kRescueDist`).
4. (W2-09) Guest `revive::g_revives` remained 0 after being revived, and confirmed KO revives were not counted in the F9 `rescues` counter.

## Root cause
1. `mods/coop/revive.cpp` (`set_down_pose`) unconditionally replayed `kDownPoseAnim` (`0xF14FAA46`, which starts upright with groan SFX and collapses) with `(0, false)` every 2.5 s even while `game::hold_pose(body, true)` was active.
2. `mods/coop/revive_logic.h` (`rescue_readiness`) had no `NoPartner` state, so `!has_partner && !partner_in_editor` fell through to `RescueReadiness::PartnerTooFar`.
3. `mods/coop/teamplay.cpp` (`status`) called `revive::rescue_readiness(...)` with the default 60 m KO revive range instead of `kRescueDist` (15 m).
4. `mods/coop/revive.cpp` only incremented `g_revives` in Host's `host_tick()` and never incremented it on Guest in `resolve()`; `teamplay::on_revived()` only updated cooldown timestamps without incrementing a revive counter for F9 display.

## Fix
- Added `COOP_FIX("revive.down_pose_once", "BUG-2258", g_down_pose_once_fix, ...)` in `mods/coop/revive.cpp` and portable `next_down_pose()` / `is_down_pose_anim()` in `mods/coop/revive_logic.h`: plays `0xF14FAA46` once on KO with `block = -1, disable_blend = true`, removes the 2.5 s replay loop, and inspects `game::drawn_state()` to re-assert Spore's binary-verified lying-corpse pose `0x05807346` (`EP1 0x00C071BE` / `0x00D85DA4`) with `(-1, true)` and a 0.5 s cooldown only if knocked into a non-down animation.
- Added `RescueReadiness::NoPartner = 5`, optional `max_range_m` parameter (defaulting to `kRescuePartnerMaxM`), and `rescue_readiness_label()` in `mods/coop/revive_logic.h`. Updated `mods/coop/teamplay.cpp` to pass `kRescueDist` (15 m) and display `i18n::tr(revive::rescue_readiness_label(rd))` (`"no partner"`).
- Incremented `g_revives` on Guest in `revive.cpp` (`resolve()`, guarded via `should_count_resolve_revive(is_host())` to avoid double-counting on Host) and incremented `teamplay::g_revives` in `teamplay::on_revived()`, displaying `g_rescues + g_revives` in the existing F9 `"Pack: ... | rescues %u ..."` format string.
- Expanded `tests/revive_tests.cpp` covering `NoPartner`, 15 m Pack Rescue range, `next_down_pose()` on/off behavior, and Guest/Host revive counting.

## Verification
no-fail-run: observed live in YouTube playthrough audit yZVymRQZivs (W2-06, W2-43, W2-08, W2-09); unit tests verified under ASan+UBSan (`tests/revive_tests.cpp`), live Wine lab pass (`creature_revive`, `team`) deferred to post-merge integration.
- `tests/revive_tests.cpp` (ASan+UBSan): `revive_tests: ok` covering `NoPartner`, `PartnerTooFar`, `PartnerInEditor`, `Ready`, `Cooldown`, `Off`, 15 m Pack Rescue range, down-pose transitions (`fix_once` on and off), and revive counting.
- `make -j$(nproc) && make test && make test-win`: PASS with 0 errors.

## History
- 2026-12-31: Opened from YouTube playthrough audit (`yZVymRQZivs`, W2-06, W2-43, W2-08, W2-09).
- 2026-12-31: Fixed in `1ef9c044` on `fix-0817-effects-world`.
- 2026-12-31: released in 0.8.17.
