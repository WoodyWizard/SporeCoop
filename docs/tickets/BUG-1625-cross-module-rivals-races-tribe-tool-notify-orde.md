---
id: BUG-1625
title: Cross-module Rivals races, Tribe tool notify order, and Space diplomacy/log polish
status: fixed
kind: bug
stage: Creature, Tribe, Civ, Space
reported: 2026-12-03
source: static ABI + cross-module audit and guest_core playtest
role: both
versions: 0.8.3.1
fixed_in: 0.8.3.2
branch: main
commits: 9afd9f79
tests: rivals_creature, rivals_tribe, rivals_tribe_polish, rivals_tribe_pop_cap, rivals_civ, rivals_space, space_rivals_rejoin_jump, space_diplomacy, creature_social_midstate
switch: none (8 surgical ordering/gating/logging fixes across existing modules without adding standalone runtime toggles)
signature:
docs:
related: BUG-1619, BUG-1624
---

## Report
Deep static Engine-ABI + Cross-Module audits against `SporebinEP1/SporeApp.exe` (`dc04aee5`) and a full 4-stage `--scenario guest_core` live playtest uncovered 6 confirmed cross-module / engine-semantic bugs and 3 live visual/log polish issues:
1. **Civ Rivals:** Selling or downgrading buildings/turrets in City Planner on a guest yielded 0 Sporebucks refund.
2. **Space Rivals:** Guest Civ -> Space draft cash payout (`OP_GRANT_MONEY`) could be overwritten back to the pre-payout budget split by `space_rivalry` `K_SET`.
3. **Space Rivals:** When Host had 2+ colonies and Guest late-joined or reconnected, Host's extra relinquished colonies kept Guest's own `my_pol()` on `civ[0]` in `space_allies`.
4. **Tribe Rivals:** Local guest saves left mod-created `g_my_tribe` (hut, tools, food mat) unstripped while stripping its citizens.
5. **Creature Rivals:** `social::enforce_table()` wiped rival home-species records every 0.5 s right after `creature_rivals::sync_rival_hostility()` wrote them every 1.0 s.
6. **Tribe Rivals (ABI/disassembly):** `unlock_tool_local()` called `Tribe_UnlockToolNotify` (`0x00CD7280`) after inserting into `cTribeUI+0xA8`, making the native unlock toast unconditionally no-op (`0x00CD7070` returns 1).
7. **Space diplomacy & logs (live playtest):** Automatic negative timer decay (`0x05B6CF09 x-0.50`) fired duplicate `"Bob complimented unknown"` toasts; `BUG-1619` null-planet guard logged 150x `[WRN]` in interstellar view; dead unherded NPCs parked at `(0,0,0)` logged `SK_WARN` in Creature/Tribe.

## Root cause
1. `civ_rivals::apply_guest_perspective()` ran before `planner_out_tick()` on the planner-close frame and overwrote `mWealth` before `net_spend = start_wealth - cur_w` was computed.
2. `space_rivals.cpp` dispatched `apply_queued_draft_money_task` without waiting for `space_rivalry`'s `g_win.known && !g_split_pending`.
3. `relinquish_host_home_now()` preserved `cCivData` on all relinquished tech-5 host planets but only stored the single `g_relinquished_host_home_planet`.
4. `tribe::save_start()` ran before `tribe_rivals::save_start()` restored perspective, so `t != player_tribe()` was false for `g_my_tribe`.
5. `social::enforce_table()` wiped every species not in wild-only `g_host_table` without skipping Creature Rivals player home species (or their guest local remaps).
6. Disassembly of `0x00CD7280` and native `Tribe_GrantEarnedTools` (`0x00CD989B..0x00CD98C5`) confirmed `Tribe_UnlockToolNotify` must run before `TribeToolSet_At(ui+0xA8, &kind)`.
7. `space_diplomacy::apply_event()` announced negative-scale decay events and bare `"unknown"` names; `gamefixes.cpp` logged `BUG-1619` every 256 frames; `npc.cpp` warned on `dead=1 && herd==0` corpses.

## Fix
- `mods/coop/civ_internal.h`, `mods/coop/civ.cpp`, `mods/coop/civ_rivals.cpp`: added `civ::planner_snap_pending()` to `hold_wealth` so `mWealth` is preserved through the planner-close frame until `planner_out_tick()` computes `net_spend`.
- `mods/coop/space_rivalry.h`, `mods/coop/space_rivalry.cpp`, `mods/coop/space_rivals.cpp`: added `rivalry::budget_known()` gate on guest Civ -> Space draft payout delivery.
- `mods/coop/space_rivals.cpp`: tracked all relinquished tech-5 host planet IDs in `g_relinquished_host_planets` (`is_relinquished_host_home()` checks both home and extra relinquished colonies).
- `mods/coop/tribe.cpp`: used `tribe_rivals::perspective_swapped() ? tribe_rivals::orig_player_tribe() : player_tribe()` in `tribe::save_start()`.
- `mods/coop/creature_rivals.cpp`, `mods/coop/social.cpp`: checked guest local species remaps in `is_player_home_species()` and skipped player home species in `social::enforce_table()`.
- `mods/coop/tribe_rivals.cpp`: moved `a_UnlockToolNotify(kind)` before `a_ToolSetAt(ui+0xA8, &k)` in `unlock_tool_local()`.
- `mods/coop/space_diplomacy.cpp`, `mods/coop/gamefixes.cpp`, `mods/coop/npc.cpp`: gated diplomacy notices on `m.scale > 0.f` with clean unknown-empire fallback, rate-limited `BUG-1619` logs (`n == 1 || (n & 0xFFFu) == 0`), and suppressed planet-center `SK_WARN` for dead unherded pool corpses.
- `tools/tests/coop_rivals_tribe.py`: updated 4-player `rels=` / `prot=` status matchers (`p0..p3`).

## Verification
- no-fail-run: multi-stage cross-module static audit and live playtest fixes verified via full `make test` and 9-test Wine lab regression matrix.
- PASS: `make coop && make test` (all 10 parts including ASan/UBSan/TSan, `re_lint`, `fixes_tests`, `tickets.py check`).
- PASS: Wine lab `out/lab/20261203-195553` (`space_diplomacy`, `creature_social_midstate`, `rivals_space`, `space_rivals_rejoin_jump`, `rivals_creature`, `rivals_civ`: 6/6 PASS), `out/lab/20261203-195827` (`rivals_tribe_polish`, `rivals_tribe_pop_cap`: 2/2 PASS), and `out/lab/20261203-200047` (`rivals_tribe`: 1/1 PASS).

## History
- 2026-12-03: opened and fixed in `9afd9f79`.
- 2026-12-03: released in 0.8.3.2.
