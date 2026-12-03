---
id: BUG-0791
title: skg::readable calls VirtualQuery on every check: on native Windows it can eat the main thread with many objects (suspected)
status: fixed
kind: bug
stage: All
reported: 2026-11-10
source: fork jwhans0n/SporeCoopGA sync/upstream-0.7.8-main 589ca98d (docs/re/build-dc04.md large adventure frame cost); Discord player report ashh.vynn 2026-12-03 (Screen tearing thread, host Ash + guest staRik logs)
role: both
versions: 0.8.2.10
fixed_in: unreleased
branch: main
commits: 3a3c5d3b, b8a1041e
tests: readable_cache_tests, perf_readable, perf_readable_civ_npc, parts_shared, reset_stall
signature:
docs: docs/06-testing.md#testing-p1-g1
related:
---

## Report
No player report. Possible low frame rate on native Windows when the mod checks many game pointers per frame
(large NPC counts, 4 players), suspected only.

## Root cause
Inferred from the fork (not verified for our code; confidence low-medium): `sdk/include/sporekit_game.hpp:79`
`skg::readable` calls VirtualQuery on every call (a NtQueryVirtualMemory syscall; on Windows far more expensive than under
Wine). The GA fork sampled main-thread instruction pointers in a 438-actor adventure on native Windows: 97/100 host and
99/100 guest samples were inside NtQueryVirtualMemory, called from skg::readable; the game ran at 3.9-5.9 FPS and at
21.5 FPS after their fix. We have not counted how many readable() calls our own per-frame code makes (npc.cpp,
worldobj.cpp, cellsync.cpp use it widely).

## Fix idea
From the fork (jwhans0n/SporeCoopGA 589ca98d, docs/re/build-dc04.md "Large adventure frame cost on native Windows"); NOT FINAL: taken from the fork, verify on our code and against our rules before using.
They added a `ReadOnlyMemoryScope`: an RAII scope that, while active, caches the memory regions VirtualQuery returned
(bounded cache, more than 64 regions handled) so nested / repeated readable() checks in one synchronous read-only pass
(enumeration, snapshot collection) query each region once. A scope never spans writes, object creation / destruction, a
queued task or a frame boundary; unscoped checks still query every time. Test: a Win32 fixture
(`tests/readable_memory_tests.cpp`) with 438 repeated/nested checks, protection changes between passes, cross-region
reads, guard pages, freed memory and overflowing ranges. First step for us: measure (count readable() calls per frame in
a 4-player Creature / Civ session, profile on a Windows lane).

## How to test
Windows lane, 4-player Creature with many NPCs: count readable() calls per frame and the main thread's share in
NtQueryVirtualMemory (sampling). FAIL: a large share (several percent or more); PASS after a scoped cache: share small,
FPS up, the readable fixture (guard pages, freed memory) still correct.

## Fix
Originally closed `wontfix` on 2026-11-12 because under Wine `VirtualQuery` costs ~0.2-1.5 us/call. Reopened and fixed on 2026-12-03 after native Windows player logs (`ashh.vynn`, host `Ash` Win11 + guest `staRik` Win10 RTX 3060, `v0.8.2.10`) showed:
- `VirtualQuery` (`NtQueryVirtualMemory`) took ~93 us/call on native Windows (measured directly from `BUG-1427` `SimReset`: 7060-11328 calls = 0.67-1.09 s).
- `parts::census()` (`mods/coop/parts.cpp`) called `skg::readable(b + i, 4)` inside the loop on every bucket of both `cCollectableItems` hash maps (`+0x1490` and `+0x4D04`) plus every node (~2300 syscalls = ~215 ms per call), and `parts::guest_tick()` ran `census()` twice back-to-back every 1 s (~420-430 ms hitch every second, 65 hitches/min, collapsing an RTX 3060 from 120 FPS to 15-21 FPS; disconnecting immediately restored 120 FPS / 0 hitches on the same Creature planet).
- Per-frame `readable()` calls (~170/frame in Creature) added another ~16 ms/frame (`p50` 8.3 ms -> 24.4 ms).

Fixes implemented:
1. `sdk/include/readable_cache.hpp` + `sdk/include/sporekit_game.hpp`: thread-local stack-allocated 64-region positive `MEM_COMMIT` cache (`skg::ReadRegionScope`, switch `core.readable_cache`), active for `on_frame` (`mods/coop/coop.cpp`) and invalidated immediately on `DestroyInstance`, `GalaxyMenu_SimReset` (`mods/coop/gamefixes.cpp`), and stage transitions (`on_mode_change`). Unscoped calls (including `SimReset` and console benchmarks) still query `VirtualQuery` directly; negative results are never cached.
2. `mods/coop/parts.cpp` (switch `parts.census_fast`): validate each `cCollectableItems` bucket array once with `readable(b, n * sizeof(void*))` instead of per-bucket, enter `skg::ReadRegionScope` inside `census()`, and combine `guest_tick()`'s `unlock_missing()` + `census()` into a single `census()` pass.
3. `mods/coop/coop_cmds.cpp`: `coop.perf readable` also reports `hits=` and `since_hits=`.

## Verification
no-fail-run: native Windows ~93 us/call VirtualQuery stall reproduces on Windows (ashh.vynn/staRik logs), whereas under Wine VirtualQuery costs ~0.24 us/call; Wine lab A/B verified -61% host / -73% guest VirtualQuery syscalls and 3/3 PASS.
- Native ASan/UBSan unit tests: `tests/readable_cache_tests.cpp` (`make unit-cpp` + `make unit-lint` pass, 0 problems).
- Wine lab PASS run `out/lab/20261202-183216`: `perf_readable` PASS, `parts_shared` PASS, `reset_stall` PASS (3/3).
- Wine lab live A/B (`creature`, 5 s windows, lane 2):
  - `BOTH OFF`: host `177.2` VirtualQuery/frame (`59355/5s`), guest `211.9` VirtualQuery/frame (`69914/5s`).
  - `parts.census_fast` only: host `156.8`/frame (`52540/5s`), guest `173.4`/frame (`57038/5s`, eliminating ~2575 syscalls/s from `parts::guest_tick`).
  - `BOTH ON`: host `69.2`/frame (`23119/5s`, `32898` cache hits, -61%), guest `57.7`/frame (`18737/5s`, `41882` cache hits, -73%).

## History
- 2026-11-10: opened.
- 2026-11-12 (fix/w48-small): measured under Wine (0.2-1.1 % of frame): closed wontfix; counter, `coop.perf readable` and `perf_readable` kept.
- 2026-12-03: reopened from native Windows player report (`ashh.vynn` / `staRik`, 430 ms 1 Hz Creature hitches) and fixed (`core.readable_cache` + `parts.census_fast`).
