---
id: BUG-2206
title: Space finale loses the pending Staff of Life if the only Core visitor leaves before reward processing
status: fixed
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-raid
commits: 9e3c4a3e
tests: tests/space_tests.cpp, tests/space_rivals_tests.cpp
switch: none (recipient-world Together Staff of Life gift obligation invariant)
signature:
docs:
related: BUG-0198, BUG-0706, BUG-1415
---

## Report
In a three-player Together game, one guest enters the galactic Core alone. A second player away
from the gate receives the announcement while their cargo is being restored or a cinematic is
playing. The visitor leaves before the second player's reward can run. The host and the other
guest stay in the same world. When the hold or UI becomes ready, the player gets no Staff of Life.
The intended shared reward for players away from the gate is described in `docs/09-coop-design.md:121`.

## Root cause
* In `mods/coop/space_finale.cpp:781-786,494-517`, a valid `K_REACHED` records the visitor in
  `g_reached_by`. For a recipient away from the gate, `reward_tick` is responsible for the gift.
* Lines 523-553 return before scheduling while busy or restoring. The held reward is recorded
  at lines 449-455 only when a restore is detected **inside an already scheduled callback**.
  A restore already in progress at the first reward tick leaves no independent reward record.
* `mods/coop/session_glue.cpp:2081-2090` invokes `player_life::forget_all` on departure. The
  finale handler (82-83) correctly removes the peer and name. Without another visitor or the
  local entered flag, all later reward ticks have lost the only record of the earned gift.

## Fix
Added portable Space finale reward state (`spacefinale::PendingCoreGift`, `spacefinale::CoreRewardState`) and
transition helpers (`on_partner_core_entry`, `forget_peer`, `cancel_for_rivals`, `reset_for_session_end`,
`reset_for_world_change`, `schedule_direct_reward`, `evaluate_reward_tick`, `begin_give_reward`,
`finish_give_reward`) in `mods/coop/space_finale.h` and wired `mods/coop/space_finale.cpp` to use them.
When an eligible Together Core entry arrives (`K_REACHED` or `K_STATE` with `F_ENTERED`), the recipient
records a world-scoped `PendingCoreGift` carrying `world_epoch` and the visitor's display name, completely
decoupled from live player slot IDs (`g_reached_by`). Departing visitors are still removed from `g_peer` and
`g_reached_by` via `PLAYER_STATE("space_finale", ...)`, so reused slots never inherit a departed visitor's
identity, while the remaining player's world obligation persists across cargo restoration and cinematic/UI
busyness. The obligation is consumed only once the game confirms `kFlagCoreTools` (retrying up to 3 times if
the tool message was not accepted) and is invalidated on world replacement (checked both in `space_finale.world`
and against `world_epoch` at tick and callback execution), session end, solo Space save, or Rivals mode.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan+LSan against the production finale reward state machine in `mods/coop/space_finale.h` (`tests/space_tests.cpp`, `tests/space_rivals_tests.cpp`); live Wine lab control (`space_finale_gone`) queued for integration pass.
switch: none (recipient-world Together Staff of Life gift obligation invariant)
- Pre-fix FAIL (`build/host/asan-ubsan/space_tests` against verbatim pre-fix reward logic): 11 FAILED across
  only-visitor departure during cargo restoration (0 tool messages), departure while cinematic/UI was busy
  (0 tool messages), unconfirmed tool-flag retry after visitor departure, slot-reuse recipient gift, world
  replacement between `reward_tick` and deferred callback execution, and late switch to solo Space save before
  callback execution, while immediate-ready, restore-with-visitor-present, and Rivals controls passed.
- Post-fix PASS (`9e3c4a3e`): `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./build/host/asan-ubsan/space_tests`
  passed (`space_tests: all passed`) and `space_rivals_tests` passed (`801 passed, 0 failed`), verifying
  Staff of Life and Achievement 42 single grant after visitor departure during restore or busy UI, retry until
  confirmed `kFlagCoreTools`, slot-reuse isolation, world-replacement invalidation, solo Space save gating,
  and Space Rivals suppression (both steady Rivals and mid-pending Together -> Rivals mode switch).
- Build and lint PASS: `make -j$(nproc)` (Windows cross-build with `-Werror`, 0 warnings), `validate_tests`,
  `fixes_tests`, `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`,
  `python3 tools/labimpact.py --check`, `python3 tools/msg_manifest.py check`, and
  `python3 tools/refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened after reproducing loss of a deferred Together reward against main c4c41e0d.
- 2026-12-30: Fixed in 9e3c4a3e on fix/l4b-raid; verified with tests/space_tests.cpp and tests/space_rivals_tests.cpp (ASan+UBSan+LSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
