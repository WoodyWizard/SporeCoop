---
id: BUG-2035
title: "Cell: missing hurt anim/VFX/audio on forwarded & PvP hits, KO/revive health ring refresh, and duplicate KO edge arrow"
status: fixed
kind: bug
stage: Cell
reported: 2026-12-22
source: UI audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 349ed351
tests: coop_cell_guest_hit.py, coop_cell_ko_bite.py, coop_cell_partner_respawn.py, coop_cell_rescue.py, cell_tests.cpp
signature:
docs:
related: BUG-0509, BUG-0714, BUG-1552, BUG-1705
---

## Report
In Cell Stage multiplayer, three visual/UI feedback gaps occurred when damage or knockout was applied via co-op network paths instead of vanilla local `Cell_DamageCell`:
1. Forwarded non-lethal hits (`hurt_avatar`) and Cell Rivals PvP hits (`apply_rivals_pvp_damage`) decremented HP and refreshed the health ring, but skipped the vanilla hurt animation jump table (`0x00E7AA0C`), hurt audio (`Cell_PlayHurtAudio 0x00E59010`), and electric/poison/bite VFX (`Cell_PlayHurtVfx 0x00E7A770`).
2. Entering KO (`go_down`), reviving (`downed_tick`), and timeout respawn mutated `kHp` directly without invoking `a_Rollover(cell, prev_hp)`, leaving the floating health ring stale until the next damage event.
3. While a partner was knocked out off-screen, `cellsync::draw_ko` drew a red edge arrow alongside `pfind`'s standard off-screen partner arrow, duplicating the indicator.

## Root cause
`hurt_avatar` and `apply_rivals_pvp_damage` bypassed `Cell_DamageCell`'s non-lethal tail (`0xE7A9D8..0xE7AA30`); `go_down` and `downed_tick` wrote `kHp` without refreshing `a_Rollover`; and `draw_ko` painted an independent off-screen arrow instead of annotating `pfind`'s unified edge arrow.

## Fix
Added `cell.hurt_feedback` (`BUG-2035`, default `true`) in `mods/coop/cellsync.h`, `mods/coop/cellsync.cpp`, and `mods/coop/cell_rivals.cpp` with binary-verified symbols `SporeCoop::Cell_PlayHurtAudio` (`0x00E59010`, passing a valid 3-float unit recoil vector as arg 6 dereferenced at `0xE590CF..0xE590D9`) and `SporeCoop::Cell_PlayHurtVfx` (`0x00E7A770`):
- Implemented `cellsync::hurt_anim_for_dmg_type(int)` matching `0x00E7AA0C` (`1->0x0E`, `3->0x0F`, `5->0x11`, else `0x10`) and `cellsync::play_hurt_feedback(...)`, invoked from `hurt_avatar` and `apply_rivals_pvp_damage` on non-lethal hits.
- Captured `prev_hp` and called `a_Rollover(cell, prev_hp)` on KO entry, revive, and timeout respawn.
- Exported `cellsync::downed_partner_tag(uint8_t id, std::string& out)` (used by `coop.cpp` `find_targets()` to annotate `pfind`'s single off-screen arrow with `"DOWN Ns"` / `"ПОВЕРЖЕН Nс"`) and suppressed the duplicate red edge arrow in `draw_ko`.
- Disable switch: `coop.fix cell.hurt_feedback off`.

## Verification
- Unit tests (`tests/cell_tests.cpp` under ASan/UBSan): verifies `hurt_anim_for_dmg_type` across all damage types and `format_downed_partner_tag` (EN/RU and invalid/NaN guards).
- Live `SPORE-lab` verification (lane 2, 0 faults on Host & Guest): `coop_cell_guest_hit.py`, `coop_cell_ko_bite.py`, `coop_cell_partner_respawn.py`, `coop_cell_rescue.py` all `RESULT: OK`.
- no-fail-run: new visual feedback hooks discovered by static binary audit of `Cell_DamageCell` tail; legacy behavior preserved behind `coop.fix cell.hurt_feedback off`.

## History
- 2026-12-22: opened and fixed (`cell.hurt_feedback`).
