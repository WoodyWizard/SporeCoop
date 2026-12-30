---
id: BUG-2136
title: Space: partner ship flags may apply twice or stay stale after a replacement
status: fixed
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-replay
commits: b923afb8
tests: tests/space_tests.cpp (Space partner ship UFO flags single path, LiveRef replacement, and cancellation (BUG-2136))
signature:
docs:
related: BUG-1785
---

## Report
A single partner ship flag update can be applied twice. When a replacement ship reuses the same address or a queued task is cancelled, the applied-state cache can disagree with the actual ship.

## Root cause
The message path schedules an individual flag write (space_msg_combat.cpp:205). The frame path also schedules a mask delta and records the intended value as applied before the setter runs (spacecoop.cpp:4126). Cache identity uses a pointer and mask. A recycled pointer can compare equal and cancellation can skip the write.

## Fix
Added `spacecoop::PartnerUfoFlagSync` in `mods/coop/space_dispatch_internal.h` and routed both `TFX_UFO_FLAG` receipt (`mods/coop/space_msg_combat.cpp`) and the Space frame tick (`mods/coop/spacecoop.cpp`) through one unified outside-frame flush path (`sync_partner_ufo_flags_peer` / `sync_partner_ufo_flags` -> `flush_partner_ufo_flags_task`). Separated desired, pending, and confirmed state, switched ship identity from raw pointer comparison to `game::LiveRef` (pointer + serial + `kUfoNoun`), tracked session and per-slot player incarnations across leave/join/world/session hooks (and `PLAYER_STATE("spacecoop")`), committed confirmed state only after `o_UFOSetFlag` writes succeed, and cleared pending state on cancellation so cancelled work retries cleanly outside Present.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan against unmodified production `mods/coop/space_msg_combat.cpp` + `mods/coop/spacecoop.cpp` plus `build/host/asan-ubsan/space_tests`; live Wine lab verification queued for integration pass.
switch: none (unifying partner ship flag application with pending/confirmed `LiveRef` validation is an unconditional correctness fix under existing `space.tools_sync`)
- Pre-fix FAIL (ASan+UBSan native repro against unmodified `mods/coop/space_msg_combat.cpp` + `mods/coop/spacecoop.cpp`): `normal` called `o_UFOSetFlag` twice (`FAIL normal: expected calls=1 actual=2, got calls=2 actual=2`), `reused-addr` left the replacement ship stale (`FAIL reused-addr: expected calls=1 actual=2, got calls=0 actual=0`), and `cancel-retry` failed to retry after a brief `!in_space()` flush cancellation (`FAIL cancel-retry: expected calls=1 actual=2, got calls=0 actual=0`).
- Post-fix PASS (`b923afb8`, `build/host/asan-ubsan/space_tests`): verified single bit change gives 1 setter call, replacement ship at the same address with a new serial receives mask 2 once with no intervening empty frame, intervening empty frame resets and re-applies once, brief `!in_space()` and external flush cancellation retry cleanly, replacement before flush rejects stale pending ops, slot reuse before flush isolates departed player flags, and world/session resets clear state cleanly.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, `python3 tools/msg_manifest.py check`, `python3 tools/refactor_oracle.py --verify`, and `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp --forbid creations.cpp:species_line.cpp`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed on `fix/l5b-replay` (`b923afb8`) and verified with ASan+UBSan `space_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
