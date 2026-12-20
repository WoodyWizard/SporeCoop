---
id: BUG-1882
title: Tribe, Civ & Squadron: Totem_AddSegment 6th-piece overflow, missing pen guards, null spatial arithmetic, and stage init guards
status: fixed
kind: bug
stage: Tribe, Civ, Space
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, binary_truth_check, host_pause_tribe, civ_coop, space_coop
signature:
docs:
related: BUG-1642
---

## Report
Four crash vectors remained across Tribe, Civ, and Squadron modules in v0.8.8.7:
1. `Totem_AddSegment` (`0x00C8DDA0`) writes a new totem segment model into slot `pieces` of the 5-slot model vector (`+0x108/+0x10C`) without checking capacity, corrupting memory on a 6th piece and crashing later in `Graphics::Model::Release`.
2. In `tribe_host.cpp`, `CMD_ACTION 25` (tame) and `CMD_ACTION 13` (egg) dereferenced `sender_tribe+0x19C4` (animal pen) and `+0x19C8` (egg pen) without checking for null (crashing for partner/NPC tribes lacking pens).
3. In `tribe.cpp` (`h_DoActionForObjects`), null entries `*it` in the spatial vector underwent `-0xC0` pointer arithmetic before lookup, and `player_tribe()` did not verify initialization/readability before calling through symbol pointers.
4. `civ.cpp`, `civ_debug.cpp`, and `squadron.cpp` lacked `!g_ok`, stage, symbol, and `skg::readable` guards in helper/enumeration paths (`civlists`, `all_vehicles`, `all_ufos`).

## Root cause
Unchecked native 5-slot totem vector write at `0x00C8DDA0` and missing defensive null/init/stage guards across Tribe, Civ, and Squadron paths.

## Fix
- `data/symbols/overrides_dc04aee5.sym`: updated binary-verified `SporeCoop::Totem_AddSegment=0x00C8DDA0` (`ret 8`, `thiscall`).
- `mods/coop/tribe.cpp`: hooked `Totem_AddSegment` (`COOP_FIX("tribe.totem_full", "BUG-1882")`) to skip adding segments when `(p_end - p_beg) / 4 >= (s_end - s_beg) / 4`; added `if (!*it) continue;` in `h_DoActionForObjects`; hardened `player_tribe()`.
- `mods/coop/tribe_host.cpp`: rejected `CMD_ACTION 25` / `13` cleanly when `sender_tribe+0x19C4` / `+0x19C8` is null.
- `mods/coop/civ.cpp`, `mods/coop/civ_debug.cpp`, `mods/coop/squadron.cpp`: added `!g_ok`, stage, symbol, and `skg::readable` guards.

## Verification
- no-fail-run: binary-verified `Totem_AddSegment` at `0x00C8DDA0` (`ret 8`) via `objdump` on GOG 2024 `SporeApp.exe`, and verified Tribe, Civ, and Space stages live with 0 faults.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `civ_coop` (`out/lab/20261218-213100`), `host_pause_tribe` (`out/lab/20261218-213342`), `space_coop` (`out/lab/20261218-213745`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit tests and live `SPORE-lab` runs.
- 2026-12-19: released in 0.8.9.
