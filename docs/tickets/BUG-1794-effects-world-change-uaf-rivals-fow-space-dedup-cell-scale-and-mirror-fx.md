---
id: BUG-1794
title: "VFX & MirrorFX: effects.cpp kWorldChange UAF & orphaned looping VFX (VIS-01), make_transform flags==0 (VIS-02), Rivals VFX fog-of-war leak (VIS-09), Space rapid-fire dedup drop (VIS-15), Cell scale VFX mismatch (VIS-20), mirror_fx drops dead stops/stealth-off (VIS-21)"
status: fixed
kind: crash
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-01, VIS-02 (effects.cpp), VIS-09 (effects.cpp), VIS-15, VIS-20, VIS-21)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387
tests: make test, smoke, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space
switch:
signature:
docs:
related:
---

## Report
1. VIS-01 (`effects.cpp:835,860`): `effects::on_message` runs before `effects::tick` on world change, touching freed `g_live[0]` or dropping freshly created `fx`.
2. VIS-02 (`effects.cpp:313`): `make_transform()` fallback leaves `Transform.flags == 0`.
3. VIS-09 (`effects.cpp:1187`, `coop.cpp:3136`): unallied Rivals world VFX leak through fog-of-war.
4. VIS-15 (`effects.cpp:849,1250`): 2.5s Space dedup silently drops rapid-fire/moved partner weapon VFX.
5. VIS-20 (`effects.cpp:807,1257`): Cell world effects ignore sender/local scale ratio.
6. VIS-21 (`mirror_fx.cpp:75,306`): `mirror()` rejects `is_dead(c)`, dropping stop/sneak-off/sprint-off/death VFX.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Register `kWorldChange` hook in `effects.cpp` and drop stale `g_live` at top of `live_add()`; set `*(uint16_t*)xf = 7` in `make_transform()`; filter unallied Rivals world VFX; refresh transform on Space dedup or limit dedup to continuous beams; scale Cell world VFX by `sender_scale / local_scale`; allow dead non-destroyed mirrors for stop/off/death VFX in `mirror_fx.cpp`.

## Verification
- no-fail-run: code/lifecycle-verified `effects.cpp` `kWorldChange` UAF, `make_transform` flags, Rivals FoW VFX, Space dedup, Cell scale, and `mirror_fx` dead stops (`VIS-01,02,09,15,20,21`).
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `smoke` (`20261211-013529`, 14/14), `rivals_creature`, `rivals_tribe`, `rivals_civ`, `rivals_space` (`20261211-014940`), `rivals_cell` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
