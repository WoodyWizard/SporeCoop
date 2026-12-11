---
id: BUG-1742
title: "Netcode: Session Re-entrancy, Deferred-Leave Callback Leak, First-Frame Relay Budget Bypass, and 16-bit Reliable Queue Wraparound"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Core, Netcode, World, Creations & Save-Strip, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0029, BUG-0861, BUG-1108, BUG-1704
---

## Report
Independent source verification confirmed 4 transport/session state-machine bugs in `mods/coop/net/`:
1. **[HIGH] `mods/coop/net/session.cpp:1478-1489, 1533-1551` (`CN-01`):** `Session::update()` captures `frame_gen = gen_` at line 1402, but does NOT check `role_ != Role::Host || gen_ != frame_gen` after calling `drop_peer(k, 0)` (NAT endpoint replacement, L1485) or `drop_told(i, ...)` / `drop_peer(i, ...)` (Host timeout loop, L1542-1544). Both synchronously invoke `cb.player_leave(id, reason)` while `delivering_ == false`, so a re-entrant `leave()`, `host()`, or `join()` immediately mutates `role_`, `gen_`, and `peers_`. Unlike `limits()` (which checks `if (role_ != Role::Host || gen_ != g0) return;` at L657), L1533 uses a bare `else` (not `else if (role_ == Role::Host)`), so if `cb.player_leave` transitions to `Role::Client` or `Role::None`, `Session::update()` continues iterating `peers_` under the wrong role and invokes Host-only `limits(now)` on Client's `peers_[0]` or closed session state.
2. **[HIGH] `mods/coop/net/session.cpp:241-254, 794-796, 857-863, 991-999, 1131-1150` (`CN-02`):** Inside `Session::handle_msg()` (invoked while `delivering_ == true`), `restarted()` only checks `g_fix.restart_gen && gen_ != g0`. When any callback (`cb.player_leave` at L857, `cb.player_join` at L992, `cb.connected` at L1132, or `cb.player_join` during `MSG_WELCOME` hydration at L1139) calls `Session::leave()`, `leave()` defers teardown via `leave_pending_ = true` without incrementing `gen_`. Because `restarted()` evaluates to `false`, `handle_msg()` keeps running into the closing session: accepting and announcing a joining peer after token-drop leave (L862+), invoking `cb.old_peer` (L998), or firing all remaining `cb.player_join` and `cb.old_peer` callbacks in `MSG_WELCOME` (L1136-1149).
3. **[HIGH] `mods/coop/net/session.cpp:550-561, 629-636, 952-975, 1407-1548` (`CN-03`):** `Session::charge()` (L556) only debits `p->relay_tokens` when `p->relay_started` is `true`, but `p->relay_started` defaults to `false` on peer creation and is only initialized inside `Session::limits(now)` (L629-636), which runs AFTER the 256-datagram UDP drain loop in `Session::update()` (L1407-1517). A newly joining guest that sends `MSG_HELLO` followed immediately by up to 255 relayed datagrams in the same host frame bypasses `net.relay_budget` completely for all 255 packets.
4. **[MEDIUM] `mods/coop/net/connection.cpp:34-69, 128-145, 201-207, 260-267` (`CN-16`):** `Connection::send_reliable()` enforces neither a byte cap nor an entry-count cap on `rel_out_` (and `Session::limits()` on Host only checks `pending_bytes() > queue_cap`, while Client never runs `limits()`). If 65,536 small reliable messages (for example 65,536 x 4 bytes = 256 KiB, far below the 32 MiB `kQueueCap`) accumulate while a peer is stalled, `next_rel_id_` (`uint16_t`) wraps modulo 65536 and collides with unacknowledged entries near the front of `rel_out_`. `(uint16_t)(m.rel_id - oldest) >= kRelWindow` (L136, L148, L202) then misclassifies wrapped entries as inside the active window, and `ack_packet()`'s `std::find_if` (L261) erases the wrong `OutMsg`, permanently corrupting ordered reliable delivery.

## Root cause
Session callbacks that mutate session lifetime (`leave`/`host`/`join`) were only guarded at `limits()` and packet boundaries rather than after every synchronous `drop_peer`/`drop_told` and deferred-leave point; per-peer relay token bucket state was initialized lazily after packet draining; and `Connection::rel_out_` bounded only per-message size (`kMaxReliable`) rather than total queued reliable IDs below the 16-bit wrap space.

## Fix
- In `Session::update()` (`mods/coop/net/session.cpp`): check `if (role_ != Role::Host || gen_ != frame_gen) return;` immediately after `drop_peer(k, 0)` at L1485 and after `drop_told`/`drop_peer` at L1542-1544; change L1533 `else` to `else if (role_ == Role::Host)`.
- In `Session::handle_msg()` (`mods/coop/net/session.cpp:796`): update the abort predicate to `leave_pending_ || (g_fix.restart_gen && gen_ != g0)` and check it at L862, L993, L1133, and L1140.
- When accepting a peer in `MSG_HELLO` (`mods/coop/net/session.cpp:952-975`), initialize `p.relay_started = true; p.relay_tokens = relay_burst; p.relay_t = this->now();` immediately.
- In `Connection::send_reliable()` (`mods/coop/net/connection.cpp`), enforce a hard message-count ceiling on `rel_out_` (e.g. `kMaxRelOut = 32768`, strictly `< 65536 - kRelWindow`) so `next_rel_id_` can never wrap onto an unacknowledged entry in `rel_out_`, and expose a drop/overflow counter (or trigger session kick on overflow) rather than silently corrupting `rel_id` ordering.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/net_tests.cpp` under ASan/UBSan:
  1. `cb.player_leave` calling `leave()` and `join()` during NAT replacement and host timeout.
  2. `cb.connected`, `cb.player_join`, and token-drop `cb.player_leave` calling `leave()` inside `handle_msg`, asserting zero subsequent callbacks or `MSG_WELCOME`/`MSG_PLAYER_JOIN` sends.
  3. Same-frame `MSG_HELLO` + burst relay exceeding `relay_burst`, asserting `relay_drops == 1` on frame 1.
  4. Queuing >32,768 tiny reliable messages without ACKs, asserting `next_rel_id_` never aliases an unacked `rel_out_` entry.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
