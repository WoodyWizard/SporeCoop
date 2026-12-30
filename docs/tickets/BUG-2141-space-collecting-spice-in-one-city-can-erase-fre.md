---
id: BUG-2141
title: Space: collecting spice in one city can erase fresh production in another
status: fixed
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-map
commits: cfb45c45
tests: tests/space_tests.cpp (BUG-2141 partial pickup delta vs legacy mode)
signature:
docs:
related: BUG-0537, BUG-1682, BUG-2128
---

## Report
When a guest collects spice from one city of a shared colony, a different city can lose spice it produced locally after the guest's most recent snapshot. The guest reported zero collected in the affected city. The loss also occurs in the handler used by a second guest.

## Root cause
GuestSpiceState::check_index sends a complete per-city vector when any city was collected, including explicit zero deltas (space_rivals_logic.h:2271-2297). The sender writes a 0xD1 delta extension and read_taken decodes it (space_planets.cpp:382-387,322-331). In apply_taken (space_planets.cpp:288-298), a zero delta fails the positive-delta condition and falls through to the legacy absolute-value branch. A lower stale amount from the guest then overwrites fresh local production. The handler runs on the host and on other guests (738,750).

## Fix
Extracted message-level delta validation, `0xD1` wire-tail parsing, and per-city application into `spacelogic::spice_taken_delta_vector_valid()`, `spacelogic::read_spice_taken_delta_tail()`, and `spacelogic::apply_spice_taken_cities()` in `mods/coop/space_logic.h` and wired `mods/coop/space_planets.cpp` (`read_taken()` and `apply_taken()`, used by both host and observing guests) to call them. Delta vs legacy absolute mode is now decided once per `K_SPICE_TAKEN` message: in a valid tagged `0xD1` vector with `space.colony_spice_delta` enabled, zero deductions (`delta[i] <= kEps`) leave a city's current spice intact instead of falling through to the legacy absolute remainder. Truncated or invalid `0xD1` delta tails are rejected rather than falling back to stale absolute values, while genuine untagged legacy packets (or `space.colony_spice_delta off`) retain original absolute-value behavior.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/space_tests.cpp`) and direct native compilation of `mods/coop/space_planets.cpp` `emit_taken_msgs`/`read_taken`/`apply_taken`; live Wine lab (`space_spice_mirror`) queued for integration pass.
switch: space.colony_spice_delta (existing BUG-1682 switch governs delta vs legacy absolute mode; verified both on and off)
- Pre-fix FAIL (`tests/space_tests.cpp` under ASan+UBSan before `cfb45c45`, plus direct execution against unmodified `mods/coop/space_planets.cpp`): `space_tests: 2 FAILED` (`recv_buf[1]` became `1.0` instead of `1.125` on both host and second guest observer when city 0 took 3 and city 1 produced +0.125 in flight).
- Post-fix PASS (`cfb45c45`, ASan+UBSan `build/host/asan-ubsan/space_tests`, `space_rivals_tests`, and direct execution against updated `mods/coop/space_planets.cpp`): `space_tests: all passed`, `space_rivals_tests: 801 passed, 0 failed`, and live `space_planets.cpp` output confirmed `[1, 1.125]` on both host and observing peer for `[3, 0]` delta with +0.125 production, `[1, 0.125]` when city 1 also collected 1, `[2, 2.25, 1.5]` on 3-city partial pickup, `[1, 1]` on untagged legacy reports and `delta_fix = false`, and rejection of truncated/negative `0xD1` tails.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp`, `python3 tools/refactor_oracle.py --verify`, `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, and `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed on `fix/l5a-map` (`cfb45c45`) and verified with ASan+UBSan `space_tests`, `space_rivals_tests`, direct `space_planets.cpp` execution, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
