---
id: BUG-2182
title: Space Armada carries ship progress and delegated leadership into the next contract
status: fixed
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-raid
commits: c65249d4
tests: tests/space_tests.cpp
switch: none (unconditional terminal contract wave-state reset invariant)
signature:
docs:
related: BUG-1647, BUG-1814, BUG-2099, BUG-2177
---

## Report
Start a second Armada in the same session. Two players accept. Before the crew fights or the host
delegates this new wave, have a third player accept. The host can reject the third player because
ships appeared in a previous contract. If the previous contract instead ended while delegated,
the host can believe a guest is already running the new wave and skip sending START entirely.

## Root cause
* In `mods/coop/space_contracts.cpp:1452-1463` a live local wave sets `g_wave_ships`. Lines
  1390-1406 set `g_remote_armada_leader` for a delegated wave. A cancelled or expired contract can
  reach `finish()` without receiving the usual terminal guest report.
* Neither `finish()` (789-812) nor creation of the next offer (930-980) resets these fields.
  Expiry of the result display (1718-1721) replaces only `g`. Lines 993-1025 use those globals
  to decide whether this new contract has progressed. The host can reject an Accept while the guest
  can still see the button (1990-1998, 2081-2084).
* An old leader still on the same planet suppresses delegation of the **new ID** at lines
  1390-1432 until the timeout or a change of location. This happens before sending anything,
  independently of the delivery order in BUG-2177.

## Fix
Added portable Space contract runtime state (`spacecontracts::ArmadaState`) and transition helpers
(`clear_contract_wave_state`, `contract_has_zero_progress`, `host_accept`, `host_finish`, `host_begin_offer`,
`expire_finished_contract`, `host_leave_target_planet`, `host_try_delegate`, `reset_runtime_all`) in
`mods/coop/space_contracts.h` and wired `mods/coop/space_contracts.cpp` to use them as its single state owner.
On every terminal contract transition (`finish`, `offer`, result-display expiry, and `reset_state`), all
contract-scoped wave markers (`wave_ships`, `wave_t`, `last_alive`, `wave_place`, `wave_result`, `left`),
delegated leader authority (`remote_leader`, `remote_start_t`), wave cooldown (`next_wave`), survey holds, and
pending host launches (`pending_host_raid`) are reset cleanly while preserving `pending_aborts` so any
previous raid mission still aborts exactly once outside `Present`. Temporary host absence
(`host_leave_target_planet`) preserves `wave_mission` and `wave_ships` without aborting, and both
`contract_has_zero_progress` and `host_try_delegate` now respect active local wave missions, away results,
and pending host launches so latecomers cannot freeload-join and temporary absence does not duplicate or
restart a live wave.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan+LSan against the production transition helpers in `mods/coop/space_contracts.h` (`tests/space_tests.cpp`); live Wine lab controls (`space_armada_return`, `space_contracts`) queued for integration pass.
switch: none (unconditional terminal contract wave-state reset invariant)
- Pre-fix FAIL (`build/host/asan-ubsan/space_tests` against verbatim pre-fix transition logic): 28 FAILED
  across local observed-ship carry into contract B (`wave_ships`, `contract_has_zero_progress`, 3rd-player
  `host_accept`), delegated-wave carry across `R_CANCELLED`/`R_TIMEOUT`/`R_LEFT` (`remote_leader` remained 1,
  3rd-player join rejected, 0 new STARTs for contract B), stale `next_wave` / `pending_host_raid` carry,
  temporary host absence delegating a duplicate wave while `wave_mission` remained active, and result expiry
  leaving `wave_ships` set, while clean-cancel and active-wave controls passed.
- Post-fix PASS (`c65249d4`): `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./build/host/asan-ubsan/space_tests`
  passed (`space_tests: all passed`) and `space_rivals_tests` passed (`801 passed, 0 failed`), verifying
  contract A -> B turnover on the same target, single deferred abort preservation, temporary host absence
  live-wave preservation, and active second-wave sign-up rejection.
- Build and lint PASS: `make -j$(nproc)` (Windows cross-build with `-Werror`, 0 warnings), `validate_tests`,
  `fixes_tests`, `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`,
  `python3 tools/labimpact.py --check`, `python3 tools/msg_manifest.py check`, and
  `python3 tools/refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened after reproducing stale host wave state against main c4c41e0d.
- 2026-12-30: Fixed in c65249d4 on fix/l4b-raid; verified with tests/space_tests.cpp (ASan+UBSan+LSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
