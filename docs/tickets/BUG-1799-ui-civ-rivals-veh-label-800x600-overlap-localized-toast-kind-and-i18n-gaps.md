---
id: BUG-1799
title: "UI, Layout & 5-Language i18n: Civ Rivals cities labeled as 'veh' (DESIGN-06), 800x600 compact dialog overlap & off-screen dropdown/tooltip clipping (DESIGN-13), English-only toast kind_of (DESIGN-14), 113+ missing i18n strings (DESIGN-16)"
status: open
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (DESIGN-06, DESIGN-13, DESIGN-14, DESIGN-16)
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
1. DESIGN-06 (`rivals.cpp:1985`, `civ_rivals.cpp:3210`): Civ Rivals total city count displayed with `'veh'` / `'техн.'` unit.
2. DESIGN-13 (`coop_ui.cpp:510,1423,2605,3565`): 800x600 overlaps recent server row 2 with footer and clamps dropdowns/tooltips to hardcoded `kH=660`.
3. DESIGN-14 (`notify_text.h:98`): `kind_of()` only checks English keywords, demoting RU/HU/ES/ZH alerts/votes to 6s blue `'info'` toasts.
4. DESIGN-16 (`i18n.h`, `rivals.cpp`, `space_rivalry.cpp`, `space_map.cpp`, `coop.cpp`, `vote.cpp`, `own_progress.cpp`, `find.cpp`): 113+ UI/notice strings missing from `i18n.h` or hardcoded EN/RU-only.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Fix Civ Rivals label to cities (or pass real vehicle count); track actual `g_dlg_h` for dropdown/tooltip clamping and adjust compact Join rows; pass explicit toast kinds and add localized fallback keywords in `notify_text::kind_of`; populate missing `i18n.h` entries and route hardcoded notices through `i18n::tr`.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
