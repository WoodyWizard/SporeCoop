---
id: BUG-2205
title: Avatar FX sends a keyed start without its matching stop once 64 keys are tracked
status: fixed
kind: desync
stage: Creature, Adventure
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-actor
commits: 26defabe
tests: tests/core_tests.cpp
switch: none (bounded stop-capacity invariant; matches mirror_fx BUG-1049)
signature:
docs:
related: BUG-1049, BUG-1252, BUG-1761
---

## Report
After the local avatar has accumulated 64 distinct outstanding effect keys,
send a new pool-1 effect and its stop. The start is transmitted and the stop
is silently skipped. A looping effect can remain visible on partner puppets.
This does not require a saturated rate limiter or a full event queue.

## Root cause
mods/coop/effects.cpp:217-222 limits the sent key table to 64. process_local
at 1069-1098 skips registration for a new key when full but still sends the
start. The corresponding stop at 1040-1047 returns before reaching the
stop-always rule. Pool-1/2 starts at 1941-1945 do not receive the timeout
assigned to keyed pool-3 effects at 1968-1970. The NPC mirror relay has a
separate table and eviction handling.

## Fix
Added fixed-capacity `effects::SentKeyTable` (`kCap = 64`) in
`mods/coop/effects.h` and wired `g_sent_keys`, `send_local_stop`,
`sync_local_avatar`, `process_local`, `tick`, and session/world resets in
`mods/coop/effects.cpp` to use it. Before any new keyed start (pool 1/2 or
keyed pool 3 with `extra != 0`) is relayed past the rate limiter, `track_start`
guarantees stop capacity by evicting the oldest tracked key with an explicit
`MSG_EFFECT` stop in its exact pool namespace (`0` or `3`) before recording and
sending the new start. `sync_avatar` also tracks the active avatar's `(ptr,
serial)` and explicitly retires any remaining tracked keys when the avatar is
replaced (new pointer or recycled serial) or dies while connected, without
prematurely stopping keys during a transient null lookup of a live avatar.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan and TSan (`tests/core_tests.cpp`); live Wine lab (`effects_release`, `effect_puppet_gone`) queued for integration pass.
switch: none (bounded stop-capacity invariant; matches mirror_fx BUG-1049)
- Pre-fix probe (`out/review-main-c4c41e0d/modules/actors/fx_stops.py`): `keys=64 hits=0 starts=64 stops=1` vs `keys=65 hits=0 starts=65 stops=0 queue_drops=0 rate_drops=0`.
- Pre-fix FAIL (`build/host/asan-ubsan/core_tests` under ASan+UBSan): `avatar fx keyed stop capacity & eviction (BUG-2205)` reported `core_tests: 15 FAILED` across 65 active keys, cross-pool eviction, combined 64-key + 256-hit burst, and avatar replacement (pointer and recycled serial), while the 63-key and 64-key controls passed.
- Post-fix PASS (`26defabe`, `build/host/asan-ubsan/core_tests` under ASan+UBSan and `build/host/tsan/core_tests_tsan` under TSan): `core_tests: all passed`, verifying 63/64/65 keys with an empty ring leave every relayed start stoppable and zero active partner effects after stops, pool 0 vs pool 3 keys remain independent, rate-dropped 65th starts never evict active keys, and combined 64-key limit + 256-hit burst + avatar replacement (new pointer and same-address recycled serial) retires all old keys and stops every new key cleanly.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`, `python3 tools/refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `26defabe` on `fix/l5a-actor` and verified with ASan+UBSan and TSan unit tests (`tests/core_tests.cpp`).
- 2026-12-30: released in 0.8.16.
