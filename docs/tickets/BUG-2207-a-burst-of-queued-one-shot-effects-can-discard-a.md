---
id: BUG-2207
title: A burst of queued one-shot effects can discard an avatar stop before relay
status: fixed
kind: desync
stage: Creature, Adventure
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-actor
commits: c60c9be8
tests: tests/core_tests.cpp
switch: none (bounded callback queue stop-admission invariant; no gameplay toggle)
signature:
docs:
related: BUG-1252, BUG-1516, BUG-2205
---

## Report
A single keyed avatar effect is active on a partner. A burst of hit effects
fills the shared ring before the next frame. The only stop for the active
effect is discarded, so the partner can keep showing a loop after the sender
stopped it. This can occur with just one outstanding key.

## Root cause
mods/coop/effects.cpp:472-515 uses a 256-slot ring with one reserved slot.
The on_hit_effect callback at 968-978 and on_local_effect at 539-548 share it.
The latter ignores a failed q_push for stops. The rate limiter's stop exemption
at 1047-1059 runs only after successful insertion and dequeue at 1661-1673.
Draining the other entries cannot recover the lost event.

## Fix
Added fixed-capacity, zero-allocation `effects::PendingQueue` in
`mods/coop/effects.h` and wired `g_q` / `q_push` / `q_pop` / `q_clear` in
`mods/coop/effects.cpp` to use it. Keyed local stops admit into a dedicated
bounded table (`kStopCap = 256`) coalesced by `(creature_ref.p,
creature_ref.serial, pool_ns, key)` while updating their monotonic `seq` so
duplicate stops never consume extra capacity and `Start -> Stop`, `Stop ->
Start`, and `Stop -> Start -> Stop` preserve exact causal order on dequeue.
Competing one-shot `hit` and `world` events are capped at `kNonLocalCap = 255`
inside the `kRingSlots = 512` ring, keeping reserved headroom for local starts
without evicting AddRef'd world effect pointers; `clear(release_fx, ...)` still
releases queued world references outside the lock only when the world is live.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan and TSan (`tests/core_tests.cpp`); live Wine lab (`effects_release`, `effect_puppet_gone`) queued for integration pass.
switch: none (bounded callback queue stop-admission invariant; no gameplay toggle)
- Pre-fix probe (`out/review-main-c4c41e0d/modules/actors/fx_stops.py`): `keys=1 hits=254 starts=1 stops=1 queue_drops=0` vs `keys=1 hits=255 starts=1 stops=0 queue_drops=1`.
- Pre-fix FAIL (`build/host/asan-ubsan/core_tests` under ASan+UBSan): `effects callback ring stop admission & ordering (BUG-2207)` reported `core_tests: 37 FAILED` across 254/255/256 competing hits with stop-then-restart, split-burst stop-start-stop, identity/pool coalescing under burst, and stop admission over 255 queued world references, while the 254-hit single-stop control passed.
- Post-fix PASS (`c60c9be8`, `build/host/asan-ubsan/core_tests` under ASan+UBSan and `build/host/tsan/core_tests_tsan` under TSan): `core_tests: all passed`, verifying 254/255/256 competing hits around one stop and stop-then-restart deliver one stop and preserve the new start, pool 0 vs pool 3 and creature/serial identities stay isolated, queued world references release cleanly once on live clear and zero times on torn-down clear, and a concurrent producer/consumer hit+stop run passes under TSan with zero data races.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`, `python3 tools/refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `c60c9be8` on `fix/l5a-actor` and verified with ASan+UBSan and TSan unit tests (`tests/core_tests.cpp`).
- 2026-12-30: released in 0.8.16.
