---
id: BUG-1769
title: "Space Squadron: Guest shot 0-dmg regression (LIVE-01), WC_DAMAGE puppet UAF (SPACE-01), asymmetric PvP escorts/turrets (SPACE-08), Guest-leader mirror drop (SPACE-13) and scaling (SPACE-14)"
status: open
kind: crash
stage: Space
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (LIVE-01 (space_coop FAIL), SPACE-01, SPACE-08, SPACE-13, SPACE-14)
role: both
versions: 0.8.7.4
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related:
---

## Report
1. LIVE-01 (`squadron.cpp:759`): `is_cosmetic_player_fx_hit(attacker)` drops Host's own authoritative `MSG_SPACE_HIT` replay because `g_applying` is not held, causing Guest Space shots to deal 0 damage (`ship #1 hp 50.0 -> 50.0`).
2. SPACE-01 (`spacecoop.cpp:4519-4527`): deferred `WC_DAMAGE` passes raw `squadron::puppet_of(origin)` into `cCombatant::TakeDamage` without `modes::space_puppet_ok(pup)` (UAF crash).
3. SPACE-08 (`squadron.cpp:506,1835,1894`, `space_rivalry.cpp:892`): Guest `type==3` escorts are invincible without `K_ESCORT_HIT` relay, and `rivalry::on_hit()` rejects own posse/colony turret hits (`attacker != my_ufo()`).
4. SPACE-13 (`squadron.cpp:1657,2028`): `sync_role()` destroys mirrors before `guest_tick()` can release them to local AI when a Guest Leader enters an editor.
5. SPACE-14 (`squadron.cpp:466,2057`): In Guest-led 3-4p systems, `apply_hit()` scales Guest 2/3 shots while `party_hit()` leaves Guest 1 unscaled.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Hold `g_applying` around Host `MSG_SPACE_HIT` `TakeDamage` replay; guard deferred `WC_DAMAGE` puppet with `modes::space_puppet_ok`; relay War hits on escort mirrors and own-empire posse/turrets; release mirrors to local AI on Guest-leader editor exit in `sync_role()`; align `apply_hit()` and `party_hit()` scaling in Guest-led systems.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
