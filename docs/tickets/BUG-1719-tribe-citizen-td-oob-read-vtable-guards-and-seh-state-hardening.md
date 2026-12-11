---
id: BUG-1719
title: "Tribe pointer & SEH safety: h_CitizenTD non-citizen +0x1014 OOB read & dead chief rescue, attacker/heal vtable guards, and social/birth/conquer SEH guards"
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: host
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe
switch:
signature:
docs:
related: BUG-1644, BUG-1673, BUG-1699, BUG-1700
---

## Report
1. **[HIGH - OOB READ CRASH / DEAD RESCUE] `TRIBE-10` (incl. `C1-3`) (`mods/coop/tribe.cpp:4625, 4679`, `h_CitizenTD`):** Line `:4625` evaluates `if (vt == pt && pt && ac && F<void*>(ac, kOwnerTribeOff) == pt)` without `is_citizen(ac)` or `skg::readable` (contrast `:4644` below). When a non-citizen combatant (`cCreatureAnimal`, Epic, `cTribeTrap`, `cTribeTool`, or projectile smaller than `0x1018` bytes) hits a player citizen, reading `ac + 0x1014` is type confusion / out-of-bounds access violation. Separately, `:4679` checks Together chief rescue without `!game::is_dead(m) && game::health(m) > 0.f`, allowing dead/KO partner members within 15 m to rescue chiefs.
2. **[MEDIUM - MISSING VTABLE / ALIVE GUARDS] `TRIBE-16` (`mods/coop/tribe_rivals.cpp:849-850, 3381-3385`, `mods/coop/tribe.cpp:4740-4747`):**
   - `attacker_owner_of` (`tribe_rivals.cpp:849-850`) checks only `!IsBadReadPtr(att_comb, 4)` before `vcall<void*>(att_comb, 0x0C / 4)` without `vtable_ok(att_comb, 0x10)`.
   - `host_tribe_ai_and_peace_tick` (`tribe_rivals.cpp:3381-3385`) checks `skg::readable` on `comb` and its vtable, but does not verify `comb` is not a dangling/destroyed combatant or that `obj` is alive before dereferencing.
   - `h_HealTick` (`tribe.cpp:4741-4747`) checks only `if (pat)` with zero `game::object_alive(pat)`, readability, or `vtable_ok` checks before reading `F<float>(pat, 0x5E0)` and calling `game::max_health(pat)`.
3. **[MEDIUM - SOCIAL UI LEAK / SEH] `TRIBE-14` (`mods/coop/tribe.cpp:976-993, 1085-1118`):** In `h_BTTick` (`:1099-1104`), when a Guest's `SocialSession` (`ss`) is absent from `g_social_snaps`, `ui+0x68` and `ui+0x7C` are not zeroed before `o_BTTick`, leaking Host's live social progress/fail flag into Guest's session. Both `h_BTTick` (`:1110-1117`) and `h_SocialSessionInit` (`:986-991`) save/restore `ui+0x68` and `ui+0x7C` without an RAII/lend-ledger guard.
4. **[MEDIUM - SEH GLOBAL CORRUPTION] `TRIBE-17` (`mods/coop/tribe_species.cpp:236-263`, `mods/coop/tribe_rivals.cpp:976-984`):** `birth_begin`/`birth_end` leave `g_birth_tribe`/`g_birth_prof` set across native `SpawnMember`/`CreateCitizen`/`o_BabyBorn` calls without RAII; an SEH unwind permanently hijacks `h_SpeciesSlot` for the rest of the session. Similarly, `h_TribeGoalListener` (`tribe_rivals.cpp:976-984`) manually saves/restores `g_conquer_hint_owner` across `o_TribeGoalListener` without RAII.

## Root cause
Missed type/vtable/liveness checks and non-RAII state swaps in Tribe Host hooks.

## Fix
- Guard `tribe.cpp:4625` with `is_citizen(ac) && skg::readable((const uint8_t*)ac + kOwnerTribeOff, 4)`, and `:4679` with `!game::is_dead(m) && game::health(m) > 0.f`.
- Use `vtable_ok(att_comb, 0x10)` in `attacker_owner_of`, check `game::object_alive(obj)` in `host_tribe_ai_and_peace_tick`, and guard `pat` in `h_HealTick` with `game::object_alive(pat) && skg::readable(pat, 0x5E4) && vtable_ok((uint8_t*)pat + 0x5A8, 0x28)`.
- Zero `ui+0x68`/`+0x7C` when `soc_swap_ui && it == g_social_snaps.end()`, and wrap `ui+0x68`/`+0x7C`, `g_birth_*`, and `g_conquer_hint_owner` in RAII + lend-ledger / top-of-tick safety resets.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe (20261210-200837), 0 faults).
- Unit tests + SPORE-lab: `tribe`, `rivals_tribe` (wild animal/Epic attacks on citizens, concurrent social sessions, births, NPC conquests).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
