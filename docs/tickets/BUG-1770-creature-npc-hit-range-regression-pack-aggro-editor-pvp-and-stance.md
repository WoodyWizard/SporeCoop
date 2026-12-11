---
id: BUG-1770
title: "Creature NPC & Pack: MSG_NPC_HIT 65m regression (LIVE-02), pack_spares_partners cCombatant mismatch (EARLY-08), 3-4p editor PvP drop (EARLY-15), allied pack defend (EARLY-17) and stuck pack stance (EARLY-18)"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (LIVE-02 (creature & team FAIL), EARLY-08, EARLY-15, EARLY-17, EARLY-18)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190, 2810c387
tests: make test, creature, team, creature_revive, rivals_creature, rivals_editor_drama
switch: none (regression fix on existing npc/creature hooks; reproduced live in 20261211-002953)
signature:
docs:
related:
---

## Report
1. LIVE-02 (`npc.cpp:420`): `BUG-1713` 65m distance cap on `MSG_NPC_HIT` rejects valid ranged/pack/test Guest hits (e.g. `dist=103.5m`), breaking Creature damage, joint-hunt bonus, DNA kill payout, and rescue.
2. EARLY-08 (`npc.cpp:2889`): `pack_spares_partners` compares `mpTarget (+0xE7C)` (`av + 0x5A8`) against raw `av` (always false), so Guest packs/families never drop aggro on Host after Peace/Alliance or Sneak.
3. EARLY-15 (`npc.cpp:4878,4902`): Guest 1 <-> Guest 2 PvP `MSG_DAMAGE` requires live Host puppets and is 100% dropped while Host is in Creature Editor.
4. EARLY-17 (`creature_hp.cpp:484`, `npc.cpp:4899,5095`): Allied Guest's pack never defends Host in Creature Rivals, and `pack_defend` skips stealth check when `attacker == game::avatar()`.
5. EARLY-18 (`player_rules.cpp:758`, `npc.cpp:978`): Guest pack sneak/sprint stance only updates on `Ability_Use`, staying stuck sneaking (alpha 0.2) or sprinting on natural exit.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Widen `MSG_NPC_HIT` plausible range cap to cover ranged/pack/sync distance (`200.f` or synced NPC radius); compare `mpTarget` against `[av, av + kCreatureSpan)` in `pack_spares_partners`; validate Guest-vs-Guest PvP via player positions/alive state when Host is in Editor; invoke `pack_defend` for Host victim in Rivals and check avatar sneaking; drive `set_guest_pack_stance` from authoritative `PlayerState` `PF_SNEAKING`/`PF_RUNNING` transitions.

## Verification
- FAIL: `20261211-002953` (`creature` and `team` failed on 65m/10k damage cap regression before fix).
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `smoke` (`20261211-013529`, 14/14 including `creature` & `team`), `creature_revive` (`20261211-014143`), `rivals_creature`, `rivals_editor_drama` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190, 2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
