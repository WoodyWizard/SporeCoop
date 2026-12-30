---
id: BUG-2164
title: A returning economic governor cannot reclaim the role one F9 click at a time
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Local systems review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-lobby
commits: 7e9411f2
tests: tests/party_tests.cpp (test_bug2164_reclaim_economic_from_f9), tests/ui_input_tests.cpp, tests/core_tests.cpp
signature:
docs:
related: BUG-1989, BUG-2163
---

## Report
A returning economic governor can remain stuck on none while using the F9 arrows in Civ Together. Wait for the
host response after each click. The right arrow requests military and the left requests religious. The host
refuses both until the old switch cooldown ends, even though it would accept economic immediately.

## Root cause
On join, session_glue.cpp:1476-1481 clears the role. role_logic.h:45-58 restores the last selection for the
cooldown exception, but the current slot still starts at zero. The F9 actions in coop_ui.cpp:1716-1722,1740-1747
call the relative step in coop.cpp:2927. After each rejected step session_glue.cpp:1960-1968 restores the role
to none. From zero neither single step selects role 2. This occurs before any successful reclaim and is distinct
from a mismatched guest timer after success.

## Fix
Made a returning governor's verified previous role (including Economic = 2) directly reachable from F9 role
arrows during cooldown while keeping host slot validation and clean newcomer behavior:

- Added `role_logic::ui_role_arrows_enabled()` and `role_logic::ui_role_cycle_delta()` in
  `mods/coop/role_logic.h`. When at role 0 with a host-verified `reclaim_role` during cooldown, F9 `<` and `>`
  arrows remain enabled and compute the direct delta (`reclaim_role`) so a single arrow click requests Economic
  (2) through `A.civ_role_cycle(delta)` and host validation.
- Added `ClientRoleSync::rejected_from_none_mask()` so against legacy hosts that omit `reclaim_role`, rejected
  probes from role 0 are skipped on the next click (making Economic reachable in either arrow direction).
- Wired `coop_ui::set_civ_role_reclaim()` in `mods/coop/coop_ui.h`, `mods/coop/coop_ui.cpp`, and
  `mods/coop/session_glue.cpp` (including full reset in `reset_lobby()`, `handle_connected()`, and
  `SESSION_STATE("session.lobby_roles")`) and updated the F9 arrow tooltip so reclaimable arrows are not marked
  on cooldown while at None.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/party_tests.cpp` (`test_bug2164_reclaim_economic_from_f9`) exercising production `ui_role_arrows_enabled()`, `ui_role_cycle_delta()`, `RoleTracker`, `ClientRoleSync`, and `MSG_LOBBY` wire roundtrips; live Wine lab (`civ_role_row`, `civ_role_damage`) deferred to integration pass.
switch: role.fix (existing BUG-0064 / BUG-1989 switch governs host reclaim tracking and lobby role metadata; F9 arrow stepping uses `ui_role_arrows_enabled` / `ui_role_cycle_delta` unconditionally)
- Pre-fix FAIL (ASan+UBSan `party_tests` before production fix): 12 failures in `test_bug2164_reclaim_economic_from_f9` (arrows disabled during cooldown on reconnect and Economic/Military/Religious unreachable via arrow click).
- Post-fix PASS (ASan+UBSan): `party_tests` ok (0 failures), `ui_input_tests` PASS (0 failures), `core_tests` all passed, `infra_crypto_equivalence_tests` ALL OK (1258 checks); Windows cross-compile `make -j$(nproc)` clean with `-Werror`.
- Adjacent controls verified: direct non-reclaim picks (Military/Religious) during Economic's cooldown are still rejected by host, Military (1) and Religious (3) remain recoverable on reconnect, legacy-host fallback reaches Economic on the second arrow click in either direction, all 3 roles remain selectable normally after cooldown expiry, and a newcomer reusing the vacated slot inherits no role or cooldown.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in `7e9411f2` on `fix/l5b-lobby`; verified with ASan+UBSan unit tests and clean Windows cross-build.
- 2026-12-30: released in 0.8.16.
