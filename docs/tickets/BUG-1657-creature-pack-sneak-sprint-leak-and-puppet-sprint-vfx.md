---
id: BUG-1657
title: "Creature: pack Sneak (0x0D) and Sprint (0x27) leak from Host to Guest packs, skip Guest packs, and puppet Sprint VFX is unsynced"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of Ability_Use (0x00D1E930), Creature_SetSprint (0x00C1AE70), modes.cpp, mirror_fx.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 385318f7, 9331a44f
tests: creature, rivals_creature, tests/creature_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1650, BUG-0463
---

## Report
1. **Host Sneak (`0x0D`) and Sprint (`0x27`) leak onto all Guests' recruited pack members:** `Ability_Use` (`0x00D1E930`) loops `cGameNounManager::GetPosseMembers()` directly and calls `CreatureSetSneaking` (`0x00C1B030`) / `Creature_SetSprint` (`0x00C1AE70`) without going through `cPosseSimulator_Relay` (`h_PosseRelay` in `npc.cpp:858`). Because Guest pack members live inside Host's `mPosseMembers`, Host toggling Sneak or Sprint toggles it on every Guest's pack.
2. **Guest Sneak (`0x0D`) and Sprint (`0x27`) never apply to Guest's own pack members on Host:** Guest's `Ability_Use` only mutates local AI-less proxies. On Host, Guest's puppet sneaks (`modes.cpp:202`), but Guest's pack stays upright, opaque, noisy (alerting enemies), and slow.
3. **Player puppet Sprint VFX (`0xE55DC391`) is never synced:** `modes.cpp:66` writes `PF_RUNNING` when speed > 6 m/s, but `PF_RUNNING` is never read anywhere in `mods/coop/`, and `mirror_fx.cpp:229-262` (`h_Sprint`) runs only on Host and explicitly skips `!game::is_puppet(c)`.

## Root cause
- `Ability_Use` (`0x00D1E930`) bypasses `h_PosseRelay` when iterating `mPosseMembers` for Sneak (`0x0D`) and Sprint (`0x27`).
- `modes.cpp:66` sets `PF_RUNNING` without a consumer on puppet drive, and `mirror_fx.cpp` ignores puppets and Guests.

## Fix
- Hooked `SporeCoop::Ability_Use` (`0x00D1E930`, `h_AbilityUse`) in `mods/coop/player_rules.cpp`: wrapped Host Sneak (`0x0D`/`0x52`) and Sprint (`0x27`/`0x50`) inside `npc::with_host_posse_only()` (`mods/coop/npc.cpp`) to stop leaking onto Guest packs, and relayed Guest Sneak/Sprint via `K_PACK_STANCE = 12` to `npc::set_guest_pack_stance()` (`SporeCoop::Creature_SetSprint`).
- Updated `creature_fill()` and added `puppet_sprint()` in `mods/coop/modes.cpp` to set `PF_RUNNING` from real Sprint bit (`av+0xFA4 & 0x20u`) and drive partner puppet Sprint VFX (`0xE55DC391`) directly.
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `creature`; `144554` `rivals_creature`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (creature), out/lab/20261209-144554 (rivals_creature).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
