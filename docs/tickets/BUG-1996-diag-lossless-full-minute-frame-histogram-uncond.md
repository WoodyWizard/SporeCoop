---
id: BUG-1996
title: Diag: lossless full-minute frame histogram, unconditional absolute max, and per-phase on_frame timing
status: fixed
kind: bug
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 8)
role: host, guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 11ac1201
tests: tests/core_tests.cpp, make test
signature:
docs:
related: BUG-1529
---

## Report
Per-minute frame-time and `mod_tick` diagnostics in `mods/coop/diag_stats.cpp` capped samples at `kFtCap = 6000`, dropping 17%..58% of frames at 120/144/240 FPS so late-minute spikes (such as a 55 ms stall past frame 6,000) disappeared completely from `perf_ft:`. Additionally, `percentile_ms()` called `std::sort` three separate times per minute on `g_ft_ms`, and `on_frame()` had no per-module timing breakdown.

## Root cause
Fixed-size `std::vector<float>` buffers with `if (size() < kFtCap)` discarded all tail samples past frame 6,000 instead of updating an unconditional running max and an O(1) histogram, and `on_frame()` only recorded one aggregate duration.

## Fix
- `mods/coop/diag_perf.h`: added portable multi-band `diag_perf::MsHistogram` (683 fixed buckets across `[0, 60000]` ms with 0.05 ms precision under 10 ms, O(1) record, zero heap allocation, 100% frame coverage at any FPS, exact unconditional `abs_max_ms_`, single-pass P50/P95/P99 with zero sorting) and `diag_perf::PhaseTracker` tracking `avg`/`p99`/`max` for `Networking`, `NPC`, `Tribe`, `Civ`, `Space`, `Social`, `UI`, and `World`.
- `mods/coop/diag_coop.h`, `mods/coop/diag_stats.cpp`: replaced `kFtCap`/`g_ft_ms`/`g_mod_ms`/`percentile_ms` with `MsHistogram` and `PhaseTracker`, preserving the `perf:` and `perf_ft:` log formats, adding per-minute `perf_phases:` lines, and implementing `coop.diag perf` phase table output.
- `mods/coop/coop.cpp`: added `support::PhaseScope` timers around each `on_frame()` phase (`Networking`, `NPC`, `Tribe`, `Civ`, `Space`, `Social`, `UI`, `World`).
- `tools/labimpact.py`: classified `mods/coop/diag_perf.h` under `diag`.
- `tests/core_tests.cpp`: added unit tests reproducing 7,200 frames (120 FPS) with a 55.0 ms spike at frame 6,500, 14,400 frames (240 FPS) with a 250.5 ms spike at frame 14,200, and `PhaseTracker` formatting/reset.

## Verification
- no-fail-run: synthetic 7,200-frame / 14,400-frame spike capture and phase breakdown verified under ASan/UBSan in `tests/core_tests.cpp`.
- PASS `make -j$(nproc) all`, `./build/host/asan-ubsan/core_tests`, `python3 tools/labimpact.py --check`, `python3 tools/ratchet_lint.py`.

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 8), implemented in `11ac1201`, verified with ASan/UBSan unit tests and Windows cross-build.
- 2026-12-22: released in 0.8.10.
