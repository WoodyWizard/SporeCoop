---
id: BUG-1713
title: "Creature wire & DNA: non-finite NPC/damage validation, 255x MSG_NPC_RESYNC amplification, and non-consuming g_credit Host DNA theft"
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
related: BUG-1659, BUG-1678, BUG-1702, BUG-1704
---

## Report
1. **[HIGH - WIRE VALIDATION / DOS] `CRE-11` (`mods/coop/npc.cpp:4505-4595, 4691-4854`, `mods/coop/net/protocol.h:555-585`, `mods/coop/nest.cpp:813-875`):**
   - `NpcSpawn::read` and `NpcState::read` perform zero `std::isfinite` checks; `npc.cpp` only sanitizes `st.vel` (`:4582`), letting NaN/Inf `pos`/`rot`/`scale`/`health`/`max_health` enter `spawn_creature`, `teleport`, and `SnapshotBuffer`. `MSG_NPC_DESPAWN` (`:4541`) omits `if (!r.ok()) return;`.
   - `MSG_DAMAGE` (`:4760-4854`): Guest (`:4801-4853`) applies `d.damage` with no `std::isfinite`/`> 0`/upper-bound check; Host (`:4762-4798`) allows a dead/out-of-range Guest to send `damage = 10000.0f` (`kMaxHit`) for an instant PvP kill, lets `d.damage <= 0` trigger `note_pvp_damage`/`relay_guest_pack_cmd`/`pack_defend`, and executes `note_pvp_damage`/`relay_guest_pack_cmd` even when `d.player == from`, `!is_player(d.player)`, or Host is in Editor (`:4773`).
   - `MSG_DAMAGE_REQ` (`:4711-4758`): lacks proximity, `!player_dead(from)`, and `g_known[from]` checks, and lets `damage <= 0` / NaN invoke `apply_damage(0)` + `relay_guest_pack_cmd`.
   - `MSG_NPC_RESYNC` (`:4691-4710`): reads `n <= 255` and calls reliable `send_spawn` in a loop with no deduplication and no rate limit (255 duplicates of one valid `id` enqueue 255 reliable spawn packets in one frame).
   - `MSG_NEST` (`:813-875`): `kKindMigrate` (`:818`) relays to all Guests before verifying `find_object(kNestNoun, pos, 15.f)` exists; `kKindMateCall` (`:832`) lacks cooldown and sender-puppet proximity check.
2. **[HIGH - DNA THEFT] `CRE-14` (`mods/coop/dna.cpp:163-179`, `mods/coop/dna_ledger.h:61-77`, `mods/coop/npc.cpp:4748, 4999`):** `dna_ledger::Credit::gain()` is `const` (non-consuming) for `2.5 s` (`kCreditSec`). In Creature Rivals or `all.shared_dna 2` (`own_progress::active()`), whenever any Guest (or Guest's pack member) kills a wild NPC anywhere on the planet, any native DNA earned by Host within the next 2.5 s (own kill, social win, ally/extinction goal card `+25/+100 DNA`, bone pile, nest migration `+50 DNA`) has `actor::current() == kNone`, matches `Cause::Hunt` for that Guest, and is stolen from Host and gifted to the rival (`dna.cpp:174-178`). In 3-4p games, a second Guest killing an NPC within 2.5 s also overwrites `g_credit.player` and steals delayed kill DNA from the first Guest.

## Root cause
Legacy Creature wire parsers predate `BUG-1702`'s `isfinite`/DoS hardening, and `dna_ledger::g_credit` uses a single non-consuming global 2.5 s window to attribute delayed kill DNA.

## Fix
- Validate `std::isfinite` on all floats in `MSG_NPC_SPAWN`, `MSG_NPC_STATE`, and `MSG_DAMAGE`; check `r.ok()` in `MSG_NPC_DESPAWN`; reject `damage <= 0`, dead/out-of-range attackers, invalid/self targets, and clamp PvP damage to a sane cap; deduplicate and rate-limit `MSG_NPC_RESYNC`; verify `nestObj` before relaying `kKindMigrate` and rate-limit/range-check `kKindMateCall`.
- Scope Host's own native DNA sources (own kills, goal cards, social wins, migrations) with `actor::Scope(0)` and make `g_credit` per-kill / consuming (or queued per kill with expected DNA) rather than a blanket 2.5 s fallback.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (creature_revive, rivals_creature, rivals_editor_drama (20261210-200837), 0 faults).
- Unit tests in `tests/fuzz_decoders.cpp`, `tests/npc_tests.cpp`, and `tests/dna_tests.cpp`.
- SPORE-lab: `rivals_creature`, `creature_dna`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
