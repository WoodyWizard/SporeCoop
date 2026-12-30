---
id: BUG-2167
title: Adventure vehicle streaming can permanently skip every vehicle after the first sixteen
status: fixed
kind: desync
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-edit
commits: 34818887
tests: tests/adventure_tests.cpp
signature:
docs:
related: BUG-1653, BUG-2100
---

## Report
In a scene with more than sixteen eligible scenario vehicles and a stable object order, the vehicles beyond
position sixteen never receive movement updates via K_VEHICLES. The affected identities depend on list order.

## Root cause
leader_stream_vehicles in adventure.cpp:4287-4349 starts each gather at the beginning of the game object list
and returns false after reaching ext::kMaxVehiclesPerBatch (16). game.cpp:581-616 stops iteration on false. Each
send emits a single batch and there is no continuation between sends. VehicleBatch in
adventure_logic.h:2839-2873 limits the wire payload per message. The SyncVehicles path in adventure.cpp:471-496
also truncates merged work to one batch, so splitting the sender by itself could still drop samples before a
drain.

## Fix
Added `VehicleStreamRotator`, `PendingVehicleSync`, `RetiredVehicleKeys`, and `decide_vehicle_sample_apply()` in
`mods/coop/adventure_logic.h` and tightened `should_sync_vehicle_hp()` to require `local_hp > 0.f`. Wired
`leader_stream_vehicles()` in `mods/coop/adventure.cpp` to gather all live vehicles via `game::for_each_live_object()`
and emit a rotating bounded wire batch (`<= ext::kMaxVehiclesPerBatch = 16`) ordered by `host_key`, covering all `N`
eligible vehicles within `ceil(N / 16)` sends regardless of object-list order or churn. Replaced `AdvNativeJob`'s
16-entry `SyncVehicles` coalescing truncation with `PendingVehicleSync` (preserving all distinct `host_key` targets
up to 1024, rejecting strictly older out-of-order UDP timestamps across 32-bit wrap, and keeping death sticky with
`hp = 0`). Updated `follower_apply_vehicles()`, `find_scenario_object_near()`, `mark_mirrored_object_dead()`, and
`VehicleKill` to use live object checks (`game::for_each_live_object()` / `game::listed()` / `game::live()`) and
retire dead/deleted `host_key`s so delayed batches cannot revive a dead vehicle or hijack a sibling vehicle. Reset
rotator and retired-key state on run and session resets.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/adventure_tests.cpp`) and an isolated production `mods/coop/adventure.cpp` probe compiling `leader_stream_vehicles`, `queue_adv_job` SyncVehicles coalescing, and `follower_apply_vehicles`; live Wine lab (`adventure_shared`) queued for integration pass.
switch: none (bounded round-robin streaming and lossless recipient coalescing invariant for `K_VEHICLES` under existing `adventure.play_full` gate and 16-vehicle wire limit)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/adventure_tests` and production `mods/coop/adventure.cpp` probe): `should_sync_vehicle_hp(0.f, 100.f)` and `should_sync_vehicle_hp(-1.f, 50.f)` falsely returned true (`adventure_tests: FAILED (2)`). In the production `adventure.cpp` probe: `n15` (15/15) and `n16` (16/16) passed, while `n17_fwd` (16/17), `n17_rev` (16/17), and `n35_multi` (16/35) permanently skipped vehicles past 16 and truncated coalescing to 16; `dead_wreck_check` revived a 0-HP vehicle to `90.0` HP; `deleted_hijack_check` moved sibling vehicle v2 to `49.0` (`probe_bug2167: FAILED (fails=8)`).
- Post-fix PASS (`34818887`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` `test_bug2167_vehicle_streaming_rotation_and_coalescing` and production `mods/coop/adventure.cpp` probe): `adventure_tests: ALL OK` covering 15, 16, 17 (forward and reversed), 24, 32, 33, and 50 vehicles within `ceil(N / 16)` sweep bounds, list churn/removals/spawns, `UINT32_MAX` key wrap, dead wrecks not starving alive vehicles, out-of-order UDP timestamps and 32-bit wrap, sticky death across coalescing, capacity eviction, and non-revival decisions. Production `adventure.cpp` probe: `n15=15/15`, `n16=16/16`, `n17_fwd=17/17` (`sweep=2`), `n17_rev=17/17` (`sweep=2`), `n35_multi=35/35` (`sweep=3`), `dead_wreck_check` (`v1_hp=0.0 v1_writes_delta=0`), `deleted_hijack_check` (`v2_writes_delta=0 v2_pos=50.0`), `probe_bug2167: PASS (fails=0)`.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `adv_editor_tests`, `ratchet_lint.py` (`object_alive 87/87`, 0 problems), `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, `refactor_oracle.py --verify`, and `tickets.py check`.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
- 2026-12-30: Fixed in 34818887 on fix/l5a-edit; verified with ASan+UBSan unit tests, production adventure.cpp probe, Windows cross-build, and repo lints.
- 2026-12-30: released in 0.8.16.
