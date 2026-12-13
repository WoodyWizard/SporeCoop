---
id: BUG-1819
title: Tribe Rivals: host crashes in SpatialEventPool query (dc04aee5:SporeApp.exe+0x98B7A9) after >50 concurrent events reallocate the vector and leave dangling spatial-index pointers
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-13
source: GitHub #228 (2026-12-12, 0.8.8.2)
role: host
versions: 0.8.8.2
fixed_in: 0.8.8.3
branch: main
commits: e7cb327b
tests: v0883_guards, rivals_tribe
signature: dc04aee5:SporeApp.exe+0x98B7A9
docs:
related:
---

## Report
During a Tribe Rivals session with 39 active tribe members on the planet, the host crashed with an access violation reading freed memory inside `SporeApp.exe+0x98B7A9` (`0x00D8B7A9`).

## Root cause
Observed in the host minidump and GOG 2024 (`dc04aee5`) disassembly:
- `SpatialEventPool` (`0x00BC8100`, lazy singleton holder at `0x0168AB6C`) constructs its `0x3C`-byte event vector `[pool+0..8]` by calling `SpatialEventPool_Reserve` (`0x00BC7CF0`, sole direct caller `0x00BC8147`) with initial capacity `0x32` (50 slots).
- `AddEvent` (`0x00BC8570`, at `0x00BC860D..0x00BC861A`) inserts raw pointers into the vector buffer into the spatial tree `[pool+0x1C]`.
- When Tribe Rivals activity exceeds 50 concurrent `0xB9D14C31` events, the backing vector reallocates and frees the old buffer (`0x1D23xxxx` -> `0x2554xxxx`) without updating the raw pointers held in the spatial tree. Subsequent spatial queries at `0x00D8B7A9` dereference the freed slot pointer and fault.

## Fix
- Added verified GOG 2024 symbols `SporeCoop::SpatialEventPool_Reserve=0x00BC7CF0` and `SporeCoop::SpatialEventPool_Ptr=0x0168AB6C` in `data/symbols/overrides_dc04aee5.sym`.
- Hooked `SporeCoop::SpatialEventPool_Reserve` in `mods/coop/gamefixes.cpp` under `COOP_FIX("game.spatial_event_pool_reserve", "BUG-1819")` to pre-reserve at least 1024 slots (`~60 KB`) so backing-vector reallocation never occurs during heavy multi-tribe battles.
- Also bumps an already-constructed empty singleton on `gamefixes::init()` and after `sim_reset_guard()`, and exposes `coop.spatialpool [probe]` for live verification.

## Verification
no-fail-run: engine UAF requires >50 simultaneous live spatial events in a crowded multi-tribe battle; verified via live hook and capacity probe plus Tribe Rivals regression.
- PASS `v0883_guards` (`out/lab/20261213-175310`): `coop.spatialpool probe` confirmed `hooked=1 fix=1 cap=1024 bumped=1` on both host and guest, 0 caught faults.
- PASS `rivals_tribe` (`out/lab/20261213-174422`): full Tribe Rivals run with `SpatialEventPool::Reserve bumped to 1024 slots` on both host and guest, 0 caught faults.

## History
- 2026-12-13: opened from GitHub #228 host crash dump.
- 2026-12-13: fixed in `e7cb327b` (`0.8.8.3`), verified live on SPORE-lab (`out/lab/20261213-174422`, `out/lab/20261213-175310`).
