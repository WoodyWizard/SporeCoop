---
id: BUG-1750
title: "Core Wire Security & NaN/Authority Hardening: Shared Resources, WorldObj Tribe Tool Hijack, Carry Drop NaN/Null-Cast, and Cell +Inf Scale"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Core, Netcode, World, Creations & Save-Strip, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0519, BUG-1662, BUG-1682, BUG-1702
---

## Report
Independent source verification confirmed 4 wire-validation, NaN/Inf, and sender-authority bugs across core gameplay modules:
1. **[HIGH] `mods/coop/shared.cpp:257-262, 489-586, 611-613` (`CN-13`):**
   - `shared::on_message()` never checks `std::isfinite(v)` on `MSG_RES` or `MSG_RES_ADD` (even though L556 checks `std::isfinite(c)` on `res.causes`). `money_clamp(NaN)` (L257-262) returns `NaN`, writing `NaN` directly into Civ money (`*p = (float)NaN`) or invoking UB via `std::lround(NaN)` in Space. On `MSG_RES_ADD` (L507/L519 and L578/L584), `std::fabs(NaN) < 1e7` skips the add yet `(v > 0 ? r.gained : r.spent) += v` executes unconditionally, poisoning `r.spent` with `NaN`.
   - Host `MSG_RES_ADD` (L499-522, L573-586) never verifies `r.mode == g_mode` or that the sender is in the host's world (`!peer_elsewhere(from)`). Because `civ_money()` remains readable during Space stage (explicitly noted at L611), a late or crafted `id=2` `MSG_RES_ADD` mutates Civ money during Space; similarly an `id=1` packet during Civ fails `get_now()` and enters `r.owed` tagged with Civ's `current_world()`. (Note: `MSG_RES` Host-only direction is already enforced by `Session::dir_gate` and Client `from == 0`.)
2. **[MEDIUM] `mods/coop/worldobj.cpp:783-827, 2207, 2223, 2238-2266` (`CN-22`):**
   - In `tool_buy()` (L800-820), when `q.riv` (Tribe Rivals) is `true` and `tribe_rivals::tribe_of_player(from)` returns `nullptr` (before assignment completes or for an unassigned/away peer), `q.want_tribe` is `nullptr`. Inside the `for_each_tool` callback, both `if (!f->riv && !player)` (L807) and `if (f->riv && f->want_tribe)` (L809) evaluate to `false`, matching ANY tribe's tool within 60 m of `pos` (including Host's or another rival's tool) and relocating/rotating it.
   - In `on_act()` (L2253-2265), when `hit != nullptr` (existing object `id != 0`), `(!C.in_place || C.in_place(from))` is NOT checked (unlike L2257 for `id == 0`), allowing a guest currently playing another world to act on objects in the Host's world.
   - In `on_snap()` (L2207, L2223), wire floats `c` (snapshot center) and `aux` (auxiliary vector) are accepted without `std::isfinite()` checks (whereas `rad` and `p` are checked at L2210 and L2226).
3. **[MEDIUM] `mods/coop/player_rules.cpp:967-974, 1004-1053` (`CN-26`):**
   - `carry_rx()` (L1005) reads `p = {r.f32(), r.f32(), r.f32()}` without checking `std::isfinite(p.x/y/z)`, relays `p` to all other guests (L1012), and pushes it to `g_puts` (L1051). In `carry_tick()` (L967), the avatar-crush safety check `net::dist(game::position(av), it->pos) < 4.0f` evaluates to `false` for `NaN`, passing `NaN`/`Inf` straight into `cSpatialObject::Teleport` (L974) every frame for 3 seconds.
   - At L1023 and L1045, `carry_rx()` calls `o_Release(pup, game::cast(cr.obj, 0x1186577), 0, 0)` without null-checking the result of `game::cast(...)` (unlike L1026-1027 right below it).
4. **[MEDIUM] `mods/coop/modes.cpp:1683-1704`, `mods/coop/net/protocol.h:506-520`, `mods/coop/net/session.cpp:1012-1025, 1187-1201` (`CN-27`):** `PlayerState::read()` and `Session::handle_msg()` perform zero `std::isfinite()` checks on incoming `pos`, `rot`, `vel`, `scale`, `agl`, or `body`. In `modes.cpp:1683-1688`, `cell_drive()` checks `std::isfinite(own)` on the local scale but tests `s_in.scale > 0` without `std::isfinite(s_in.scale)`. A `+Inf` scale satisfies `> 0`, computes `k = +Inf`, multiplies `pos` and `vel` into `Inf`/`NaN` (L1692-1693), and writes them directly into `cell_move(c, s.pos)` and `c + 0x08` (L1704-1709).

## Root cause
Several core packet handlers checked subsets of float fields or authorization checks while omitting sibling fields (`v` in `shared.cpp`, `c`/`aux` in `worldobj.cpp`, `p` in `player_rules.cpp`, `scale`/`pos`/`rot`/`vel` in `PlayerState`/`cell_drive`, `want_tribe == nullptr` in `tool_buy`, and `in_place` on `hit != nullptr` in `on_act`).

## Fix
- In `shared::on_message()` (`shared.cpp:489`): reject `!std::isfinite(v)` immediately; on Host `MSG_RES_ADD`, require `r.mode == g_mode` and that `from` is in the host's world, and move `(v > 0 ? r.gained : r.spent) += v` inside the `std::fabs(v) < 1e7` validated branch.
- In `worldobj.cpp`: add `if (q.riv && !q.want_tribe) return;` at the top of `tool_buy()`; require `!C.in_place || C.in_place(from)` at the top of `on_act()` (covering both `hit` and `K.buy`); validate `std::isfinite` on `c` and `aux` in `on_snap()`.
- In `player_rules.cpp`: reject `carry_rx()` when `kind != K_DROP` and `!net::finite3(&p.x)` (or unreasonable planet coordinate magnitude); null-check `void* sp = game::cast(cr.obj, 0x1186577); if (sp) o_Release(pup, sp, 0, 0);` at L1023 and L1045.
- In `modes.cpp:1683`, require `std::isfinite(s_in.scale) && s_in.scale < 1e4f`; also validate `std::isfinite` on `PlayerState` `pos`/`rot`/`vel`/`scale` in `PlayerState::read()` (or `Session::handle_msg()` before delivering/relaying).

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Extend `tests/fuzz_decoders.cpp` and `tests/validate_tests.cpp` with NaN/+Inf payloads for `MSG_RES`, `MSG_RES_ADD`, `MSG_PLAYER_STATE`, `worldobj` snapshots, and `carry_rx`; unit-test `tool_buy` with null rival tribe and `shared::on_message` cross-stage `MSG_RES_ADD`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
