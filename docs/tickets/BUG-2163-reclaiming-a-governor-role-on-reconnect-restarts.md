---
id: BUG-2163
title: Reclaiming a governor role on reconnect restarts the cooldown only on the guest
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Local systems review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-lobby
commits: 49677cd7
tests: tests/party_tests.cpp (test_bug2163_reclaim_cooldown_sync), tests/core_tests.cpp, tests/infra_crypto_equivalence_tests.cpp
signature:
docs:
related: BUG-1989, BUG-1817
---

## Report
On a Civ Together host a guest first chooses military at t=100, then rejoins and reclaims military at t=200. At
t=221 the host is ready to accept a change. The guest still shows 99 seconds remaining and refuses to send the
new request.

## Root cause
mods/coop/role_logic.h:45-58,146-177 lets the host restore the previous window for a returning identity. The
client resets its tracker on a new session in session_glue.cpp:2185-2191. Reclaiming the previous role starts a
fresh local window. The lobby reply (net/lobby.h:25-42, session_glue.cpp:1960-1969) confirms the role but
carries no elapsed time. The local check in set_role at 2345-2357 prevents even a direct request, and
coop_ui.cpp:2586-2590 disables both arrows.

## Fix
Added host-authoritative relative cooldown synchronization for `MSG_LOBBY` and legacy-host fallback in
`mods/coop/role_logic.h` and `mods/coop/session_glue.cpp`:

- Added `role_logic::LobbyRoleTail` (`u16 rem_tenths` in 0.1 s units clamped to `1200`, plus `u8 reclaim_role`)
  with portable `write_lobby_role_tail()` and `read_lobby_role_tail()`, appended as optional trailing bytes in
  `send_lobby()` after `net::write_lobby(..., write_acks=true)` sorted by ID when `g_role_fix` is active. Legacy
  `<= 0.8.15` readers ignore trailing bytes cleanly.
- Added `RoleTracker::reclaim_role_of()`, `window_remaining_tenths()`, `lobby_tail_of()`, and
  `sync_from_host()` to project the host's relative remaining window onto the guest's own local clock without
  comparing absolute machine clocks across peers.
- Added `ClientRoleSync::apply_lobby_update()`, `effective_cooldown_left()`, and `prepare_local_change()` and
  wired `handle_lobby_message()`, `role_cooldown_left()`, and `set_role()` in `mods/coop/session_glue.cpp` to
  preserve the original cooldown timestamp on a verified reclaim and defer cooldown blocking to the host when
  connected to a legacy host that omits the trailing cooldown metadata.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/party_tests.cpp` (`test_bug2163_reclaim_cooldown_sync`) exercising production `role_logic::RoleTracker`, `ClientRoleSync`, `LobbyRoleTail` codec, and `net::write_lobby`/`read_lobby` across skewed clocks, legacy hosts, and slot reuse; live Wine lab (`civ_role_row`) deferred to integration pass.
switch: role.fix (existing BUG-0064 / BUG-1989 switch governs sorted lobby roles and trailing cooldown synchronization)
- Pre-fix FAIL (ASan+UBSan `party_tests` before production fix): 8 failures in `test_bug2163_reclaim_cooldown_sync` (`p.guest.cooldown_left(1, 10.0) == 20`, `p.guest.cooldown_left(1, 20.0) == 10`, `p.guest.cooldown_left(1, 31.0) == 0`, `p.guest_pick("t:guestA", 2, 221.0, 31.0, sent) && sent`, `p.host_role == 2 && p.guest_role == 2`).
- Post-fix PASS (ASan+UBSan): `party_tests` ok (0 failures), `core_tests` all passed, `infra_crypto_equivalence_tests` ALL OK (1258 checks); Windows cross-compile `make -j$(nproc)` clean with `-Werror`.
- Adjacent controls verified: premature switch at t=210 still blocked on both host and guest, real switch at t=221 starts a fresh 120 s cooldown on both sides, reclaim after cooldown expiry starts no new cooldown under +8000 s clock skew, legacy host without trailer defers cleanly to host authority, and a newcomer reusing the vacated slot inherits 0 cooldown and 0 reclaim role.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in `49677cd7` on `fix/l5b-lobby`; verified with ASan+UBSan unit tests and clean Windows cross-build.
- 2026-12-30: released in 0.8.16.
