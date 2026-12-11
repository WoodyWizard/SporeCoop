---
id: BUG-1794
title: "VFX & MirrorFX: effects.cpp kWorldChange UAF & orphaned looping VFX (VIS-01), make_transform flags==0 (VIS-02), Rivals VFX fog-of-war leak (VIS-09), Space rapid-fire dedup drop (VIS-15), Cell scale VFX mismatch (VIS-20), mirror_fx drops dead stops/stealth-off (VIS-21)"
status: open
kind: crash
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-01, VIS-02 (effects.cpp), VIS-09 (effects.cpp), VIS-15, VIS-20, VIS-21)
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
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
