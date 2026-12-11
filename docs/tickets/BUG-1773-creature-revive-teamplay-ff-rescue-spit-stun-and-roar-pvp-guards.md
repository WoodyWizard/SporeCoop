---
id: BUG-1773
title: "Creature Combat & Revive: FF killer pack_rescue & downed helper (EARLY-10/11), Host spit/pack stun & K_STUN_NPC peace bypass (EARLY-12/DESIGN-09), Guest airborne stun bypass (EARLY-13), Rivals Roar/Siren on neutrals (EARLY-14/DESIGN-10)"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (EARLY-10, EARLY-11, EARLY-12, EARLY-13, EARLY-14, DESIGN-09, DESIGN-10)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, creature, team, creature_revive, rivals_creature
switch:
signature:
docs:
related:
---

## Report
1. EARLY-10 (`teamplay.cpp:80-149`): Friendly-Fire killer triggers `pack_rescue` ('Killer saved Victim') and already-downed partners still grant rescue & regen.
2. EARLY-11 (`revive.cpp:327`): `down_now` treats already-downed teammates (`1 HP, PF_DEAD=0`) as standing, triggering doomed 2s party wipe + 10% DNA penalty.
3. EARLY-12 / DESIGN-09 (`player_rules.cpp:139,335,1348`): Host `spit_after_hit`, Host pack `h_Stun`, and `K_STUN_NPC` lack PvP/peace/proximity checks.
4. EARLY-13 (`player_rules.cpp:166,1309`): Guest `K_STUN_PLAYER` bypasses airborne melee immunity.
5. EARLY-14 / DESIGN-10 (`player_rules.cpp:526-556`): Creature Rivals Guest Roar/Siren Song affects Neutral/Allied rivals' families and packs.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Exclude downed teammates & recent FF attackers in `teamplay.cpp` and `revive.cpp:down_now`; enforce `pvp_allowed`/peace/proximity in `spit_after_hit`, `h_Stun`, `K_STUN_NPC`, and `roar_one`; include melee/ability flag in `K_STUN_PLAYER` and gate with `guest_drops_air_hit`.

## Verification
- no-fail-run: code/unit-verified audit fixes (`EARLY-10..14`) across revive, teamplay, and player rules.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `creature`, `team` (`20261211-013529`), `creature_revive` (`20261211-014143`), `rivals_creature` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
