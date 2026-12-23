---
id: BUG-1994
title: Tests: fix sim_chaos_tests 20 Hz state_due pacing, 4-player reorder test, and virtual frame accumulation
status: fixed
kind: bug
stage: Tools
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 6)
role: host
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 1a0bc86e
tests: tests/sim_chaos_tests.cpp, make test
signature:
docs:
related: BUG-1093
---

## Report
`tests/sim_chaos_tests.cpp` had two simulation fidelity bugs: (1) `test_4p_shared_uplink_mtu()` claimed 20 Hz `PLAYER_STATE` sending (`400` sends over 20 s) but advanced `next_pstate = now + 50` inside 16 ms steps, producing only 313 sends (~15.6 Hz), and `sim::PeerNode::maybe_tick()` drifted virtual frame time the same way; (2) `test_snapshot_rx_reordering_4p()` claimed 4 players with 20% reordering, but only created Host + 2 Guests (missing the 3rd guest) with 25% reorder probability, and checked only counts instead of exact entity IDs and duplicate-delivery absence.

## Root cause
The simulator used naive `now + period` timers instead of the game's phase-preserving `net::state_due()` (`mods/coop/net/interp.h`), and `test_snapshot_rx_reordering_4p()` omitted guest `g3`, exact ID set verification, and duplicate-application counters.

## Fix
- `tests/sim_harness.h`: updated `PeerNode::maybe_tick()` to preserve virtual frame phase (`next_tick_ms += tick_period_ms` with catch-up resync only beyond two periods).
- `tests/sim_chaos_tests.cpp`: included `net/interp.h` and switched `test_4p_shared_uplink_mtu()` to real `net::state_due()`, asserting ~400 sends in 20 s (true 20 Hz), exact chunk IDs `0..239`, and 0 duplicate chunk applications; added 3rd guest `g3` (true 4 players) and aligned 20% reorder rate in `test_snapshot_rx_reordering_4p()`, asserting exact live entity IDs `{1..8}` (with `{9..16}` swept) and 0 duplicate cycle sweeps; added exact GA actor key (`100..159`) verification and 0-duplicate chat verification across all 20 chaos seeds.

## Verification
- no-fail-run: simulator accuracy improvements verified under ASan + UBSan + LSan (`sim_chaos_tests`: 363 checks, 0 failed, up from 223 checks).
- PASS `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./build/host/asan-ubsan/sim_chaos_tests` (`363 checks, 0 failed`).

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 6), fixed in `1a0bc86e`, verified under ASan+UBSan+LSan.
- 2026-12-22: released in 0.8.10.
