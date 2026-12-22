---
id: BUG-2024
title: Creature: restore Guest packmates after Host editor save, show Guest pack UI cards during Host editor, tighten pack tether and fix Guest packmate social participation
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 0be70679
tests: tests/npc_tests.cpp, pack_editor_cap, social_sing
switch: npc.pack_editor_cap
signature:
docs:
related:
---

## Report
When Host saved in the Creature Editor, Guest's recruited packmates disappeared on Host's return. While Host was inside the Editor, Guest's pack UI cards vanished (preventing pack management/kicking) and distance-culled away packmates could be falsely dismissed. In active play, Guest packmates stalled near Host on brief puppet hiccups and barely contributed or stopped echoing abilities during rounds 2-4 of Guest social games.

## Root cause
1. `npc.cpp` `pack_save_end()` moved and discarded `g_pack_save_suspended` whenever `!game::in_creature_stage()`, leaving Guest packmates stripped from `mPosseMembers` so `host_pack_prune()` permanently pruned them.
2. `with_host_posse_only()` directly copied raw `mPosseMembers` pointers without COM refcount / liveness checks or `mNumTransientPosseMembers` (`posse + 0x1C`) reconciliation.
3. `check_away_pack_deaths()` treated any unloaded (`!listed`) away packmate as dead and sent `K_DISMISS`.
4. `away_locals()` called `a_PosseAdd` with `+0xE68 = 1` (temp flag) to bypass brain cap, causing native UI to skip creating Guest's pack cards.
5. `ai_target()` immediately froze packmates with `exit_bt` + `game::stop` + `ai_skip_sentinel()` on a 1-frame puppet hiccup, and `host_tick()` only pulled packmates at > 90 m.
6. `social.cpp` `guest_pack_bonus()` only scanned `pack_owners_snapshot()` at 0.25x (cap 5), missing `g_pack_rebind`/`g_flock_members`, and `echo_guest_pack_social()` did not top up packmate social cooldowns before `play_ability()`.

## Fix
- Deferred unrestorable `g_pack_save_suspended` entries into `g_pack_save_restore_pending` in `mods/coop/npc.cpp` and flushed them in `host_tick()` / `posse_reconcile()` before `host_pack_prune()`.
- Hardened `with_host_posse_only()` using `game::LiveRef`, balanced `a_NmRemovePosse`/`a_NmAddPosse`, and `social_logic::reconcile_temp_count()` on `posse + 0x1C`.
- Restricted `check_away_pack_deaths()` via `npc_logic::away_packmate_confirmed_dead()` to listed creatures that are explicitly dead or `<= 0` HP.
- Added `o_UiAddPosse`/`a_UiAddPosse` card restoration in `away_locals()` after `+0xE68` is reset to `0`.
- Added a 2.0 s puppet-hiccup grace window (`pack_should_freeze_missing_owner`) in `ai_target()` and throttled `game::walk_to` pull at > 30 m (`pack_tether_action`), keeping teleport catch-up at > 90 m.
- Updated `mods/coop/social.cpp`: `guest_pack_bonus()` iterates `npc::guest_pack_creatures(from)` within 28 m at 0.55x per ally (cap 10), and `echo_guest_pack_social()` widens range to 28 m and calls `top_up_social_cooldowns(mc)` before `play_ability()`.
- Added unit tests in `tests/npc_tests.cpp`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (00:49:00-01:47:45) + lab verification
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `npc_tests` away-death/tether/hiccup tests): PASS
- Live SPORE-lab PASS: `20261222-130347` (`pack_editor_cap` guest temp=0 clean, host UI leak=0, 3-member cap strict), `20261222-125529` (`social_sing`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 0be70679; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
