---
id: BUG-1709
title: "Creature Pack & Combat: PosseMemberCanDefend Host-distance break, mPosseMembers COM leak, Together pack FF, thrown-rock peace bypass, and peace aggro"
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
related: BUG-1650, BUG-1652, BUG-1657, BUG-1658, BUG-1674, BUG-1678, BUG-1687, BUG-1699
---

## Report
1. **[HIGH - NATIVE ABI / PACK BROKEN] `CRE-02` (`mods/coop/npc.cpp:1023-1027`, `mods/coop/creature_hp.cpp:501-505`):** Both `relay_guest_pack_cmd` (`lo == 0x10`) and `pack_defend` gate pack combat on `SporeCoop::PosseMemberCanDefend` (`0x00D7D0E0`). Verified via `objdump`: `0x00D7D0E0` calls `0x00D7CFA0`, which calls `cGameNounManager::GetAvatar()` (`0x00B1FD00`, Host's avatar) and returns `false` whenever `dist(member, host_avatar) >= 50.0f` (`[0x01582E0C]`) or between `10.0f` and `50.0f` while Host moves away. In Creature Rivals (100-600 m apart) or roaming Together Guests, Guest's pack ignores attack and defend orders.
2. **[HIGH - COM REF / POSSE SLOT LEAK] `CRE-04` (`mods/coop/npc.cpp:817-846, 3452-3467`):** `destroy_proxy_object` calls `guest_pack_untrack_ptr(r.p)` -> `guest_pack_untrack_id(id, true)` which defers `a_UiRemovePosse` and `a_NmRemovePosse` via `H->run_outside_frame` gated on `game::live(ref)`, and immediately executes `game::destroy_creature(r.p)` (`DestroyInstance` `0x00B22560`) synchronously at `:3465`. Disassembly of `0x00B22560`, `0x00B20CC0`, and `0x00B200F0` confirms `DestroyInstance` marks `mIsDestroyed = 1` without removing the creature from `cGameNounManager::mPosseMembers` (`+0x5C..+0x60`) or `CreatureUI`. When the deferred callback runs, `game::live(ref)` always returns `nullptr`, leaking `mPosseMembers` COM refs, permanently blocking new recruits, and leaving ghost portrait cards.
3. **[HIGH - TOGETHER FRIENDLY FIRE] `CRE-08` (`mods/coop/npc.cpp:1012-1016, 4977-5013`):** In Together mode (`!creature_rivals::active()`), `relay_guest_pack_cmd` (`:1012`) only validates targets inside `if (... && creature_rivals::active() && ...)`, and `damage_filter` (`:4979`) only blocks pack/family-vs-pack/family hits inside `if (creature_rivals::active())`. A Guest's recruited pack can attack and kill Host's home family and other players' pack members.
4. **[HIGH - RIVALS PEACE BYPASS] `CRE-09` (`mods/coop/npc.cpp:4977-5012`):** In Host's non-puppet `damage_filter` branch, `att_owner` is never set when Host throws a rock/stick (`type == 6 && attacker == nullptr && player_rules::in_throw_contact()`, unlike line `:5024` below). Host's thrown rocks/sticks bypass Creature Rivals peace to kill Neutral/Allied Guests' family and pack members, and skip `teamplay`/`party` scaling on wild NPCs.
5. **[MEDIUM - PEACE/SNEAK AGGRO] `CRE-21` (`mods/coop/npc.cpp:2802-2846`, `pack_spares_partners`):** Line `:2803` skips `!creature_hp::host_party(c)` (excluding all Guest home-family members in Rivals) and lines `:2832-2845` only clear targets/stimuli pointing at `game::puppets()`, never `game::avatar()` (Host). After Peace/Alliance or Sneak, Guest 1's pack keeps attacking Host and Guest 1's family keeps chasing Guest 2.
6. **[MEDIUM - AI TARGET LOCK] `CRE-27` (`mods/coop/npc.cpp:1586-1604`, `ai_target`):** Initializes `best = std::min(net::dist(np, game::position(av)), kPartnerAiRange)` without checking `game::is_dead(av) || g_ai_host_sneaking`, keeping wild predators locked onto a dead or sneaking Host instead of a visible nearby Guest.

## Root cause
Host-centric assumptions in `PosseMemberCanDefend`, `pack_spares_partners`, `ai_target`, and `damage_filter`, plus synchronous destruction racing against deferred `run_outside_frame` posse untrack.

## Fix
- For Guest-owned pack members (`owner >= 1`), swap `mpAvatar` to `owner`'s live puppet (via `game::swap_open`) across `a_CanDefend(c)` or replace with a direct `< 50.0f` distance check to `owner`'s puppet plus liveness check.
- In `destroy_proxy_object` / `guest_pack_untrack_id`: call `a_NmRemovePosse(nm, c)` synchronously before `game::destroy_creature(r.p)` (or defer `destroy_creature` until after `do_remove` finishes `a_UiRemovePosse` and `a_NmRemovePosse`).
- In `npc.cpp`: enforce `!creature_hp::drop_partner_hit(target)` and `pack_owner_of_creature(target) >= 8` for Together `lo == 0x10` and `host_party` vs `host_party` in `damage_filter`; compute `host_throw_hit` before `:4977` and treat it as `att_owner = 0` at `:4982` and `:5006`.
- In `pack_spares_partners`: include `creature_family_owner(c) < rivals::kMaxPlayers` when `crivals` is true, and clear `game::avatar()` targets/stimuli for `c_owner >= 1`.
- In `ai_target`: initialize `best = kPartnerAiRange` when `game::is_dead(av) || g_ai_host_sneaking`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (creature_revive, rivals_creature, rivals_editor_drama (20261210-200837), 0 faults).
- Unit tests in `tests/npc_tests.cpp` and `tests/creature_rivals_tests.cpp`.
- SPORE-lab: `rivals_creature`, `creature_pack`, `creature_throw`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
