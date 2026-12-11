---
id: BUG-1743
title: "Netcode: Handshake Validation Ordering (rel_id != 0 & Pre-Validation Peer Eviction), Client Roster Validation, and WSAECONNRESET Drain Stall"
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
related: BUG-0778, BUG-1003, BUG-1007, BUG-1281, BUG-1551
---

## Report
Independent source verification confirmed 3 handshake, client-roster, and Windows UDP transport bugs:
1. **[MEDIUM] `mods/coop/net/session.cpp:851-879, 1325-1349, 1455-1489` (`CN-14`):**
   - `carries_hello()` (L1333-1334) reads and discards `rel_id` via `r.u16()`. A datagram containing a valid `MSG_HELLO` with `rel_id != 0` passes `carries_hello()`, calls `make_room(from)` (evicting a legitimate half-open peer), allocates a `Peer` expecting `next_in_rel_ == 0`, buffers into `rel_in_` forever without delivery or `MSG_REJECT`, and occupies the slot for the full 10 s half-open timeout.
   - In `MSG_HELLO` token reconnect (L851-879), `drop_peer(k, 0)` runs at L857 before checking `compat::conflict(...)` (L870), allowing a same-token HELLO from an incompatible wire-family version to drop the live peer before being rejected. (Note: freeing the old peer's slot ahead of `alloc_id()`/`max_players` is intentional for 4/4 crash-rejoin per L846, so only pre-slot compatibility checks should precede `drop_peer`.)
   - In `Session::update()` NAT endpoint replacement (L1455-1489), once an accepted peer has been silent for >2 s (common during Spore loads/editor saves), an incoming datagram from the same IP:port with a new `conn_id` calls `drop_peer(k, 0)` at L1485 without first validating `rel_id == 0`, `compat::is_fork`, `nh.proto == kProtoVersion`, `nh.build == build`, or `compat::conflict`.
2. **[MEDIUM] `mods/coop/net/session.cpp:1069-1175` (`CN-15`):**
   - `MSG_WELCOME` handling (L1069-1152) lacks `if (welcomed_) return;`, so a duplicate `MSG_WELCOME` overwrites `my_id_` and `roster_` and re-fires `cb.connected()` and `cb.player_join()` for every roster entry.
   - `MSG_WELCOME` never validates `wl.your_id >= 1 && wl.your_id < kMaxPlayers` (L1107). `wl.your_id == 0` collides with Host ID 0 and causes L1189 (`st.id == my_id_`) to drop all host `MSG_PLAYER_STATE` updates; `wl.your_id >= kMaxPlayers` breaks fixed `[kMaxPlayers]` arrays downstream.
   - `MSG_PLAYER_JOIN` (L1169) unconditionally executes `roster_.push_back(pj.p)` without validating `pj.p.id < kMaxPlayers`, deduplicating existing IDs, or bounding `roster_.size()`.
3. **[LOW] `mods/coop/net/udp.cpp:274-278` (`CN-28`):** On Windows/Wine/Proton, if `SIO_UDP_CONNRESET` (`udp.cpp:226`) fails or is ignored by a Wine build, an ICMP Port Unreachable from one abruptly closed peer causes `recvfrom()` to fail with `WSAECONNRESET`. `UdpSocket::recv_from()` returns `0` at L276, which breaks `Session::update()`'s 256-datagram drain loop (`if (n <= 0) break;` at `session.cpp:1414`), stranding remaining valid datagrams from other peers in the OS socket buffer until the next frame.

## Root cause
Handshake pre-checks in `carries_hello()` and NAT/token replacement checked only partial criteria before evicting slots/peers; client-side `MSG_WELCOME`/`MSG_PLAYER_JOIN` trusted host wire fields without idempotency or bounds checks; and `UdpSocket::recv_from()` conflated `WSAECONNRESET` with `WSAEWOULDBLOCK`.

## Fix
- In `carries_hello()` (`mods/coop/net/session.cpp:1333-1337`), capture `uint16_t rel_id = r.u16();` and require `rel_id == 0` for `MSG_HELLO`.
- In `Session::handle_msg()` (L851) and `Session::update()` (L1455-1489), verify `proto`, `build`, `!is_fork`, and `!compat::conflict(...)` (plus password proof) BEFORE calling `drop_peer(k, 0)`.
- In `Session::handle_msg()` client branch: ignore duplicate `MSG_WELCOME` when `welcomed_` is true; reject `MSG_WELCOME` if `wl.your_id == 0 || wl.your_id >= kMaxPlayers`; in `MSG_PLAYER_JOIN`, reject `pj.p.id >= kMaxPlayers`, update-in-place if `pj.p.id` already exists in `roster_`, and bound `roster_.size() <= kMaxPlayers`.
- In `UdpSocket::recv_from()` (`mods/coop/net/udp.cpp:274-278`), loop internally on `WSAECONNRESET` up to a small bounded retry count (e.g. 16 iterations) rather than returning `0` or reusing `kRecvSkipped` (so oversized-datagram metrics `recv_skipped_` stay accurate).

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/net_tests.cpp` covering `rel_id != 0` HELLO rejection, incompatible-version HELLO failing without evicting a live peer, duplicate `MSG_WELCOME`, invalid `your_id` (`0` and `kMaxPlayers`), duplicate/excess `MSG_PLAYER_JOIN`, and `WSAECONNRESET` loop continuation.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
