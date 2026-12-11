---
id: BUG-1788
title: "Space Persistence & Emigration: on_session_end wipes Rivals emigration store (SPACE-10), StarType filter includes Black Holes & rejects binary stars (SPACE-11), rejoin restore-window clobbers gifted tools/spice/badges (SPACE-12)"
status: open
kind: bug
stage: Space
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (SPACE-10, SPACE-11, SPACE-12)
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
1. SPACE-10 (`space_rivals.cpp:2709-2713`): `on_session_end()` clears `g_emig_store` before Host saves Spore, discarding all Rivals Guest homeworlds.
2. SPACE-11 (`space_rivals.cpp:905`, `space_rivals_logic.h:132`): `stype < 2 || stype > 6` passes Black Holes (2) & Proto-Planetary disks (3) while rejecting binary stars (7..12).
3. SPACE-12 (`space_trade.cpp:945,1003`, `space_badges.cpp:413`): incoming `K_TOOL`/`K_SELL`/`K_BADGE_PROGRESS` apply during rejoin before restore completes and get overwritten.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Preserve `g_emig_store` across `on_session_end()` until world/serial switch; fix `StarType` filter to `stype < 4 || stype > 16`; defer `K_TOOL`/`K_SELL`/`K_BADGE_PROGRESS` while `spaceext::hold_grants()` / restore window is pending.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
