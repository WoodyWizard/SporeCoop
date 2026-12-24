---
id: BUG-2081
title: cell: fix 7 Cell Stage bugs from spore-decomp audit (update hook, VFX, FreeAttachment, off-screen poison/loot, PvP hurt feedback, kSpare)
status: fixed
kind: bug
stage: Cell
reported: 2026-12-23
source: spore-decomp cross-audit (P0-05, P0-06, P0-07, P1-08, P1-09, P1-10, P2-02)
role: both
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: e38b6ee7 aa5b479a
tests: make test, cell_coop
signature:
docs:
related: BUG-1822, BUG-2035, BUG-2053
---

## Report
Cross-auditing Cell Stage against `spore-decomp` uncovered 7 confirmed bugs:
- `P0-05`: Custom-calling-convention cell update path missed Host/Guest sync parity and ASLR-safe rebasing.
- `P0-06`: Electric, mating-call, and poison VFX were cleared during `0x00E59E80` without post-update re-assertion.
- `P0-07`: Attached cell cleanup bypassed `FreeAttachment` (`0x00E59200`) and lacked `h_ExecInter` downgrade handling.
- `P1-08`: Off-screen Guest poison clouds and poison NPCs near off-screen Guests were stripped/culled on Host by `SoftBodyLod`'s `ActiveBox` gate.
- `P1-09`: Off-screen Guest part drops were rejected by Host `ActiveBox` inner 75% gate and global `mGoldenCell` (`G+0x516C`) lockout/eviction.
- `P1-10`: `play_hurt_feedback` passed `dmg_type == 6` (unhandled default in `Cell_PlayHurtAudio`, cancelling hurt anim next frame) and inverted recoil direction `(vp - ap)` instead of `(ap - vp)`.
- `P2-02`: `h_PartAlloc` `kSpare` (slot 1499) left `owner[1499] == 0`, causing `SP_sUpdateFluidParticles` to wrap-teleport it into the viewport box.

## Root cause
`SPCellGame` viewport `ActiveBox` culling, `mGoldenCell` singleton eviction, `Cell_PlayHurtAudio` switch/sign conventions, and `owner[1499]` particle wrapping operated on single-player assumptions.

## Fix
1. Wave 1 (`e38b6ee7`): Fixed `0x00E59E80` + ASLR-safe custom-CC asm wrapper on `0x00E7A190` (`P0-05`), added post-`0x00E59E80` VFX re-assertion (`P0-06`), and wired `FreeAttachment` (`0x00E59200`) + `h_ExecInter` downgrade (`P0-07`).
2. Wave 2 (`aa5b479a`):
   - Exempted off-screen puppets and `cellType == 5` poison clouds inside `in_partner_view` in `h_SoftLod` (`mods/coop/cellsync_physics.cpp`, `mods/coop/cellsync_combat.cpp`, `P1-08`).
   - Expanded `ActiveBox` and saved/cleared `G+0x516C` around `o_SpawnLoot`, and protected peer-needed type-6 tokens in `h_SoftLod` (`mods/coop/cellsync_tiles.cpp`, `mods/coop/cellsync_physics.cpp`, `P1-09`).
   - Remapped `dmg_type == 6 -> 4` and flipped recoil direction to `normalize(ap - vp)` in `mods/coop/cellsync.cpp` (`P1-10`).
   - Set `owner[kSpare] = cell ? cell : 1` in `mods/coop/cellsync_physics.cpp::h_PartAlloc` (`P2-02`).
   - Added unit tests in `tests/cell_tests.cpp`.

## Verification
PASS: `make test` (`cell_tests` + full 10-suite run) and live 2-instance lab run `out/lab/20261223-203616` (`cell_coop` PASS in 84 s, 0 faults).
no-fail-run: engine audit fixes verified against retail EP1 disassembly, unit tests in `tests/cell_tests.cpp`, and live `cell_coop` run `out/lab/20261223-203616`.

## History
- 2026-12-23: identified via spore-decomp audit and fixed in `e38b6ee7` (Wave 1) and `aa5b479a` (Wave 2).
- 2026-12-23: released in 0.8.11.
