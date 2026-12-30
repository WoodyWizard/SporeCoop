---
id: BUG-2189
title: Guest pack sync treats an unperformed posse or UI addition as complete
status: fixed
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-actor
commits: 5852b06b
tests: tests/npc_tests.cpp
switch: none (sync completion invariant; gated by existing social::g_guest_recruit_fix)
signature:
docs:
related: BUG-1256, BUG-1827
---

## Report
A guest receives a valid pack owner entry for a live proxy. If Creature UI or
the noun manager is missing just when the first deferred addition runs, the
corresponding pack card or posse entry is skipped. Routine sync and later owner
snapshots do not revisit the missing step while the binding stays valid.

## Root cause
mods/coop/npc.cpp:2364-2422 binds the proxy before posting the callback. The
callback checks the noun manager and UI independently. Neither failed lookup
clears the binding or records unfinished work. Subsequent passes skip every
bound id at 2383. guest_tick at 4871 and set_guest_pack_owners at 7466-7472
both use this same path. LiveRef checks correctly protect replacements but
say nothing about whether an addition was performed.

## Fix
Added `npc::GuestPackState` (`gen`, `posse_done`, `ui_done`, `posse_pending`,
`ui_pending`) as the per-entry payload of `g_guest_my_pack`
(`mirror::Registry<uint16_t, GuestPackState>`) and extracted the portable sync
planner and executor (`sync_guest_pack_plan`, `mark_guest_pack_pending`,
`apply_guest_pack_adds`) in `mods/coop/npc.cpp`. `guest_pack_sync()` now tracks
noun-manager posse addition and Creature UI card addition independently, retries
only whichever step has not yet succeeded and is not already in flight, clears
pending flags on callback exit or post refusal, and binds each deferred
`GuestPackAdd` to the live owner, `LiveRef`, and monotonic binding generation so
dismissals, proxy replacements, and same-address serial recycles invalidate old
queued retries. Explicit user dismissals in `h_PosseRemove` also remove the id
from `g_guest_pack_owners` to avoid immediate resurrection before host `K_PACK`,
and `pack_save_end` clears `posse_done` if `noun_manager()` is absent during
save restore.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/npc_tests.cpp`); live Wine lab (`guest_pack_recruit`, `pack_editor_cap`) queued for integration pass.
switch: none (sync completion invariant; gated by existing social::g_guest_recruit_fix)
- Pre-fix FAIL (`build/host/asan-ubsan/npc_tests` under ASan+UBSan): `guest pack sync partial recovery (BUG-2189)` reported `npc tests: 13 FAILED` across missing UI on first drain, missing noun manager on first drain, missing both, post refusal, dismissal/rebind/generation invalidation, and temporary `leaving_stage`, while the available-both control passed.
- Post-fix PASS (`5852b06b`, `build/host/asan-ubsan/npc_tests` under ASan+UBSan): `npc tests: all passed`, verifying independent UI and noun-manager recovery to exactly 1 card and 1 membership across 10 ticks and 2 owner refreshes, no duplicate enqueues before drain, recovery after post refusal or temporary `leaving_stage`, and invalidation of stale retries across dismissal, local untrack + re-recruit, pointer replacement, and recycled serial.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`, `python3 tools/refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `5852b06b` on `fix/l5a-actor` and verified with ASan+UBSan unit tests (`tests/npc_tests.cpp`).
- 2026-12-30: released in 0.8.16.
