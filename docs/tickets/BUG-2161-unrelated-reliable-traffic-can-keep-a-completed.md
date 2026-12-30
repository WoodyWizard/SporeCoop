---
id: BUG-2161
title: Unrelated reliable traffic can keep a completed world share in flight
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: World and session review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-save
commits: fd0d3305
tests: tests/net_tests.cpp (test_bug2161_world_drain_prefix_boundary)
signature:
docs:
related: BUG-0405, BUG-1435, BUG-1368
---

## Report
The host can keep treating a guest as still receiving its world even after every world message was acknowledged. Later lobby or gameplay messages on the same link can hide the guest's transition from the menu into the stage and delay recovery.

## Root cause
mods/coop/world.cpp:3357-3368 tracks a drain after sending MSG_WORLD_DONE. The loop at 3399-3417 waits for Session::Link::pending to reach zero or a 600 s timeout. This counts the whole connection (net/session.cpp:442-454), including messages queued later. share_in_flight at world.cpp:1027-1039 includes the drain. While it exists, session_glue.cpp:589-620 resets both timing anchors and ignores the guest's menu transition. This also affects the departure check at 817-843 and the Civ barrier in host_busy.cpp:283-308. Lobby updates run every second even without gameplay changes (session_glue.cpp:898-926).

## Fix
Upgraded `net::Connection`'s internal monotonic reliable message counter (`next_rel_id_`, `OutMsg::rel_id`, and
`SentPkt::rel_ids` in `mods/coop/net/connection.h` / `connection.cpp`) to 64-bit while keeping the 16-bit wire
format identical, and added `rel_prefix_end()` and `rel_prefix_acked(uint64_t end)` checking
`rel_out_.empty() || rel_out_.front().rel_id >= end` so earlier gaps and all fragments before the boundary block
while messages queued at or after `end` are ignored across 16-bit wire ID wraps. Added connection-bound
`Session::rel_prefix_end()` and `Session::rel_prefix_status()` in `mods/coop/net/session.h` / `session.cpp`
(keeping `net_out_edges == 0`). Updated `world::Drain` and `begin_drain()` / `drain_tick()` / `drop_drain()` in
`mods/coop/world.cpp` to capture `(conn_id, rel_end)` right after `MSG_WORLD_DONE` is queued, release as soon as
that reliable prefix is acknowledged regardless of subsequent lobby/resource traffic, and immediately discard the
boundary on player leave (`PLAYER_STATE`, `g_drop_peer_fix`) or when a replacement connection reuses the peer ID.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan, regular `make unit-net`, and `make test-tsan` compiling production `net/connection.cpp`, `net/session.cpp`, `world.cpp` drain logic, and `world_rx::Transfer` (`tests/net_tests.cpp`); live Wine lab (`share_sync`) queued for integration pass.
switch: none (transport-layer reliable prefix tracking invariant for world transfer drain)
- Pre-fix FAIL (`tests/net_tests.cpp` `test_bug2161_world_drain_prefix_boundary` under ASan+UBSan against pre-fix `world.cpp` `l.pending > 0` drain check): `FAILED (10)`, reproducing drain extension past world ACK at 200 ms RTT with lobby/resource traffic (extending `load_wait` past 6 s), 1200 ms RTT sustained lobby overlap holding drain open, earlier gap + post-DONE traffic, fragmented DONE + later traffic, reliable ID wrap across 65536 + later traffic, and stale drain surviving same-slot reconnect with a new `conn_id`.
- Post-fix PASS (`fd0d3305`): `test_bug2161_world_drain_prefix_boundary` -> `ALL OK` under ASan+UBSan; full `make unit-net` (8 shards + `net_runner_selftest` + `fakepeer_check`), `make test-asan` (8 shards + `--nofix` + `--old-dbbf` + `--old-refpack`), and `make test-tsan` (`release_tsan` + `core_tests_tsan` + `net_tests_tsan` 8 shards + `--old-merge`) all passed.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (`net_out_edges=0`, `store.cpp -> world.cpp` absent), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
- 2026-12-29: Fixed on `fix/l4b-save` (`fd0d3305`) and verified with `unit-net`, ASan+UBSan, TSan, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
