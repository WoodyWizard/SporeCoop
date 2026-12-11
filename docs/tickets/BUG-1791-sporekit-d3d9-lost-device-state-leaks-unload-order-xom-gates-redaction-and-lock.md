---
id: BUG-1791
title: "SporeKit Runtime & D3D9: Lost-device overlay & g_tri_failed latch (VIS-05), D3D9 state/0x0-bb leaks (VIS-06), teardown_module unload order (CORE-02), XOM stack scan (CORE-06), hook gate 1ms race (CORE-07), INI redaction bypass (CORE-12), world_to_screen_drawn race (CORE-15)"
status: open
kind: crash
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-05, VIS-06, CORE-02, CORE-06, CORE-07, CORE-12, CORE-15)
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
1. VIS-05 (`sporekit/d3d9hook.cpp:628`): overlay pass lacks `TestCooperativeLevel() == D3D_OK`, drawing on lost font and permanently latching `g_tri_failed = true`.
2. VIS-06 (`sporekit/d3d9hook.cpp:254,320,630,759`): missing scissor/SRGB/color-write/separate-alpha-blend resets, 0x0 windowed backbuffer dims not refreshed from `GetDesc`, and `!g_font` skips all overlay tris.
3. CORE-02 (`sporekit/mods.cpp:63-95`): `teardown_module()` calls `on_unload()` before removing hooks/subs/diag/UiProcs and even when `keep_image == true`.
4. CORE-06 (`sporekit/exceptions.cpp:35`, `watchdog.cpp:258`, `diag.cpp:319,330`): `PAGE_EXECUTE` included in readable/code masks.
5. CORE-07 (`sporekit/hooks.cpp:210`): 1ms gate deactivation risks unhandled `0x80000003` breakpoint crash.
6. CORE-12 (`sporekit/diag.cpp:558`): `redacted_ini()` misses case-insensitive/spaced keys & UTF-8 BOM.
7. CORE-15 (`sporekit/gamehooks.cpp:385`): `world_to_screen_drawn()` reads `g_drawn` without `g_drawn_mu`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Guard overlay pass with `TestCooperativeLevel() == D3D_OK`; refresh `g_bb_w/h` from `bb->GetDesc`, reset D3D9 state block + `SEPARATEALPHABLENDENABLE=FALSE`, run tris when `!g_font`; remove hooks/subs/UiProcs before `on_unload()` and skip `on_unload()` on `keep_image`; strip `PAGE_EXECUTE` from readable/scan masks; keep draining hook gates >=500ms; normalize INI keys in `redacted_ini()`; lock `g_drawn_mu` in `world_to_screen_drawn()`.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
