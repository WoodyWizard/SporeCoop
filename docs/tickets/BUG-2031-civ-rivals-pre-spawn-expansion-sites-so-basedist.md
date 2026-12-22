---
id: BUG-2031
title: Civ Rivals: pre-spawn expansion sites so BaseDistance Far and large/coastal capital selection work on fresh 2p planets, add Civ Rivals match-start barrier and defer takeover/rejoin toasts
status: fixed
kind: bug
stage: Civ
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: d92c94aa
tests: tests/civ_tests.cpp, rivals_civ, rivals_civ_spec_sw
switch: civ.rivals_start_barrier
signature:
docs:
related:
---

## Report
In 2-player Civilization Rivals matches with `BaseDistance::Far`, the guest repeatedly spawned right next to the host or received a tiny/landlocked capital instead of a far full-sized coastal capital. Host also began simulating Civ stage immediately while the guest was still receiving/loading the world, the `"took command"` notice fired while the guest was still in the Galaxy Menu, takeover color/specialty strings were not localized, rejoining 27 minutes into a match re-triggered the `"Starting specialty"` toast/picker, and the F9 Rivals overlay rendered a stray `": ("` when enemy wealth was hidden.

## Root cause
1. On a fresh planet only 1-2 nearby NPC cities have spawned when `host_ensure_assignments()` runs; remaining planet sites are still queued in `cCivExpansion + 0xB0` (`mSitesLeft`), so `filter_best_capital_tier()` and `select_base_nation()` only saw those initial sites. Additionally, `civ_rivals.cpp` pre-filtered candidates by matching native specialty before calling `select_base_nation()`, letting specialty match override `BaseDistance::Far`.
2. Host did not wait for connected lobby guests to finish loading into `modes::kCiv` on fresh Civ Rivals entry.
3. `host_ensure_assignments()` emitted `C.notice(...)` and stamped `g_takeover_at[pl.id]` immediately on assignment before the guest reached `modes::kCiv`, and `format_rival_takeover_notice()` built raw English strings instead of using `i18n::tr`.
4. Reclaim reset `g_takeover_at[pl.id] = now` and `g_extra_spec_vehs[pl.id] = 0`, and neither `SavedNation` nor `SK_ASSIGN` carried an authoritative specialty-lock/availability state, so rejoining guests saw `can_pick_my_specialty() == true` again.
5. `hook_extra_ui_rows()` formatted hidden-wealth rows as `"  %s [%s]: (%s)"` / `"  %s: (%s)"`.

## Fix
1. In `civ_rivals.cpp::host_ensure_assignments()`, before assigning fresh (non-reclaimed) guests, check `cCivExpansion + 0xB0` (`mSitesLeft`) and pre-spawn sites via `civ::host_spawn_next_city_instant()` (capped at 10 iterations) while `mSitesLeft > 0` and either `base_distance() != Near` or no unreserved `!is_small && is_coastal` candidate exists. Removed native-specialty pre-filtering ahead of `BaseDistance` and moved `preferred_spec` into `civ_rivals_logic::select_base_nation()` as an in-band tiebreaker only (`max(40 m, 15% of span)`).
2. Added a Civ Rivals match-start barrier (`civ.rivals_start_barrier`) in `host_busy.cpp` that pauses Host via `cGameTimeManager::Pause(0x4BF38A7)` once `GameCiv + 0xB4 == 10` (avoiding `GameCiv_Update` / `CivGame_EditorReturn` refcount interference) with `"Waiting for players to load into Civilization..."`, releasing immediately when all connected guests enter `modes::kCiv`, on stage exit/disconnect, or after a 35 s cap.
3. Deferred `"took command"` notices and `g_takeover_at` start until `coop_core::peer_mode(pid) == modes::kCiv`, and localized `format_rival_takeover_notice()` via `i18n::tr` keys.
4. Preserved `g_takeover_at` / `g_extra_spec_vehs` across reclaim, persisted `SavedNation::spec_pick_locked` (optional `0x4C` store tail), and synced an authoritative `can_pick_spec` bitmask via a backward-compatible `0x50` tail on `SK_ASSIGN` so rejoining guests never re-open the starting specialty picker or toast.
5. Fixed hidden-wealth formatting in `hook_extra_ui_rows()` to `"  %s [%s]: %s"` / `"  %s: %s"`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (02:21:35, 02:49:16, 02:52:52-02:55:25 3/3 Far failures)
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `civ_tests` Far/specialty tiebreak & SK_ASSIGN roundtrips): PASS
- Live SPORE-lab PASS: `20261222-130347` (`rivals_civ`: pre-spawned all 10 planet sites, `BaseDistance::Far` picked 854.4 m farthest capital, >50% majority win + catch-up + draft), `20261222-125529` (`rivals_civ_spec_sw`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in d92c94aa; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
