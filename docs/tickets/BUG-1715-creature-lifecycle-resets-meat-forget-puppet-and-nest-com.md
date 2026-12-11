---
id: BUG-1715
title: "Creature lifecycle & cleanup: g_meat/g_herd_serial/g_audit resets, missing forget_puppet & serial check, nest epoch COM release, and residual social/puppet/dna resets"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, creature_revive, rivals_creature, rivals_editor_drama
switch:
signature:
docs:
related: BUG-1674, BUG-1699
---

## Report
1. **[HIGH - LIFECYCLE / ABA / COM LEAK] `CRE-26` (incl. `C4-2`) (`mods/coop/npc.cpp:491-492, 520, 3456-3467, 3517, 3566, 3666, 4400-4489, 6250-6251`; `mods/coop/creature_hp.cpp:67, 259-268`; `mods/coop/nest.cpp:365-379, 420-425, 878`):**
   - `npc::on_world_change()` and `npc::on_session_end()` never clear `g_meat_sent`, `g_meat_eaten`, `g_herd_serial`, or `g_audit`/`g_audit_under`/`g_audit_stuck`. Stale `uint16_t` IDs in `g_meat_eaten` carry over across worlds/sessions, subtracting stale bite deltas from unrelated proxies (`:4615`) and sending bogus `MSG_NPC_MEAT` deltas to the next Host; `g_meat_sent[peer]` also never prunes destroyed NPC IDs.
   - `creature_hp.cpp:67` keys `g_puppets` by raw `void*` without `object_serial`, and 5 proxy detach paths in `npc.cpp` (`:3456, :3459, :3517, :3566, :3666`) call `game::puppet_unregister` without `creature_hp::forget_puppet`, causing ABA to return stale `max_hp`.
   - `nest::on_session_end()` (`:878`) calls `clear_mirrors()` -> `remove_mirror(m)`, which gates COM `Release()` of `m.herd`/`m.egg` on `g_epoch == game::world_epoch()`. If `world_epoch` advanced right before disconnect, `remove_mirror()` leaks COM refs instead of calling `drop_old_mirror(m)`. `g_still` and `g_sent_eggs` are also never cleared.
2. **[LOW - RESIDUAL RESETS / READABILITY] `CRE-36` (`mods/coop/social.cpp:1112, 2092-2113`; `mods/coop/puppets.cpp:153-205, 967-968`; `mods/coop/dna.cpp:371, 426-435`; `mods/coop/drama.cpp:145-154`):**
   - `social.cpp:2092-2113` does not reset `g_prompt_npc`/`g_prompt_at`/`g_meter_*` and `g_pending` (`:1112`) is `SESSION_STATE` only (not cleared on `kWorldChange`).
   - `puppets.cpp:153-205` leaves stale raw pointers in `g_pass_puppets[]`/`g_social_puppets[]`/`g_pass_avatar` until next frame's tick; `g_trace_rdead`/`g_trace_rspecies` (`:967-968`) lack `PLAYER_STATE`/`SESSION_STATE` resets.
   - `dna.cpp:371, 426-435` never erases fallback ephemeral `"id:<n>"` wallets on `kPlayerLeave`/`kSessionEnd`, leaking wallets across slot reuse for peers without stable keys.
   - `drama.cpp:145-154` (`attack_place`) dereferences `((void**)tools[0])[1]` and `tribe` vtable without `skg::readable` guards.

## Root cause
Omissions in `BUG-1699` lifecycle reset sweep and raw-pointer table hygiene across Creature modules.

## Fix
- Clear `g_meat_sent`, `g_meat_eaten`, `g_herd_serial`, and `g_audit*` in `npc::on_world_change()` and `npc::on_session_end()`, and prune removed NPC IDs from `g_meat_sent[*]`.
- Call `creature_hp::forget_puppet(p)` on all 5 proxy detach paths (`npc.cpp:3456, 3459, 3517, 3566, 3666`) and validate `object_serial` in `creature_hp::g_puppets`.
- In `nest::clear_mirrors()`, call `drop_old_mirror(m)` when `g_epoch != game::world_epoch()`, and clear `g_still`/`g_sent_eggs` on world/session reset.
- Reset `social.cpp` prompt/meter fields and `g_pending` on `kWorldChange`; null matching entries in `g_pass_puppets`/`g_social_puppets` on despawn and reset `g_trace_*`; erase `"id:<id>"` wallets on leave/session-end in `dna.cpp`; add `skg::readable` guards in `drama::attack_place()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (creature_revive, rivals_creature, rivals_editor_drama (20261210-200837), 0 faults).
- Unit tests + `coop.lifecycle held` assertions after session end and world reload in SPORE-lab (`creature`, `rivals_creature`).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
