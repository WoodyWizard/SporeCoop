---
id: BUG-2169
title: Repeated unconfirmed share saves can send an unchanged older world after retries
status: fixed
kind: desync
stage: All
reported: 2026-12-29
source: Local review of the world sharing save loop
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-save
commits: c2180c64
tests: tests/store_tests.cpp (test_share_save_freshness_final_retry_bug2169)
signature:
docs:
related: BUG-0276, BUG-0231, BUG-0332, BUG-2144
---

## Report
On a host with a readable older version of the same planet, four accepted save posts with no confirmation and no newer file can end in a successful share of the old version. If the Tribe stage change has requested a host reload, the host also starts the reload path. The frequency of this sequence in the game is unknown.

## Root cause
mods/coop/world.cpp:967-984 posts a save and records the slot timestamp before completion. The pending share waits up to 10 s (3181-3192, 3211). The no-confirmation freshness check at 3236-3257 only runs while p.saves < 3. The fourth post with identical timestamps falls through to share_now at 3266. An existing readable file can satisfy share_now (1392-1427) without proving a fresh write. The success path then records the peer share and may call host_reload_now at 3287-3295. This differs from the autosave notice in BUG-2144.

## Fix
Separated the no-box freshness check from the retry budget in `pending_shares_tick()` (`mods/coop/world.cpp`).
When no saved box was observed and `world.share_settle` is enabled, freshness is now verified on every attempt,
including the final fourth post (`p.saves == 3`), and a zero/unreadable slot timestamp is also treated as stale.
While `p.saves < 3`, a stale slot retries as before; once retries are exhausted on a still-stale slot, `share_now`
is skipped so no old bytes are read or sent, `g_planet_missing` is cleared, and the existing failure path runs
(`g_feed`, `g_peer_last_share.erase`, `g_share_failed`) without marking the peer synchronized or triggering
`host_reload_now()` solely for the failed share. Valid no-box completions (including on attempt 4) and BUG-1505
multi-peer reload semantics when another guest did receive a fresh share are preserved.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `pending_shares_tick()` from `mods/coop/world.cpp` with `world_rx::Transfer` (`tests/store_tests.cpp`); live Wine lab (`share_fresh`, `share_retry`, `share_sync`) queued for integration pass.
switch: world.share_settle (existing BUG-0276 freshness switch governs the check; no new switch needed)
- Pre-fix FAIL (`tests/store_tests.cpp` `test_share_save_freshness_final_retry_bug2169` under ASan+UBSan compiling unmodified production `pending_shares_tick()`): `store_tests: 13 FAILED`, reproducing unchanged v1 bytes shared to the guest on attempt 4 (with unchanged mtime and with zero mtime), peer marked synced in `g_peer_last_share`, zero failure callbacks, unwanted `host_reload_now()` call, and stale v1 sent to a second peer in the BUG-1505 two-peer scenario.
- Post-fix PASS (`c2180c64`, ASan+UBSan `build/host/asan-ubsan/store_tests`): `store_tests: all passed`, confirming 4 posts with unchanged v1 (or zero mtime) share 0 old bytes, keep `g_peer_last_share` empty, fire `g_share_failed` once, and skip `host_reload_now()`; confirming v2 only at attempt 4 (without box) lets the guest receive and load v2 once via `world_rx::Transfer` and triggers one host reload; attempt 1 (with/without box), attempt 3 (without box), and BUG-1505 two-peer controls all pass.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (`net_out_edges=0`, `store.cpp -> world.cpp` absent), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
- 2026-12-29: Fixed on `fix/l4b-save` (`c2180c64`) and verified with ASan+UBSan `store_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
