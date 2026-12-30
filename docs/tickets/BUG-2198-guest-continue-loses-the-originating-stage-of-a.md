---
id: BUG-2198
title: Guest Continue loses the originating stage of a pending Rivals draft payout
status: fixed
kind: desync
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l6-race
commits: 558f4a04
tests: tests/rivals_tests.cpp (test_bug2198_guest_continue_draft_payout_source_stage), tests/rivals_equivalence_tests.cpp (test_shared_draft_lifecycle), tests/wire_golden_tests.cpp (test_wire_rivals)
signature:
docs:
related: BUG-1552, BUG-1817, BUG-2056
---

## Report
When a guest retains a Rivals draft payout and later continues as host, the source stage can become
unrestricted. A claim for the wrong stage can consume a reward reserved for a later transition.

## Root cause
mods/coop/wire/rivals.h:230,313,399,539 only transports pending_payout amounts. A fresh guest keeps
pending_payout_stage at Stage::None. world.cpp:2483-2499 exports the guest snapshot for Continue.
rivals.cpp:2349-2350 exports the missing stage as 255, rivals_logic.h:2035-2042 accepts it, and
rivals.cpp:507-512 restores it. take_pending_payout_for at rivals_logic.h:1443-1455 permits any source for None.
For example tribe_rivals.cpp:4428 looks for Creature while civ_rivals.cpp:4821 looks for Tribe.

## Fix
Extended the shared backward-compatible `wire::rivals::Snapshot` trailer (from `BUG-2197`) with flag 2 (`kSnapExtPayoutStage`: `4 x u8 pending_payout_stage`) in `mods/coop/wire/rivals.h`, and tightened zero-balance source resets in `mods/coop/rivals_logic.h` and `mods/coop/rivals.cpp` (rebased `session` wire lock in `mods/coop/net/messages.lock`):

- Replicated `pending_payout_stage[4]` per player in `Snapshot::from_state()` / `write()` / `read()` / `apply_to()` while keeping `kWireVersion = 1` and the v1 prefix byte-identical so `<= 0.8.15` readers continue decoding cleanly.
- Kept legacy v1 host handling explicit: snapshots without `kSnapExtPayoutStage` reset `pending_payout_stage` to `Stage::None` (clearing any stale stage from earlier state).
- Reset obsolete `pending_payout_stage` to `Stage::None` whenever a player's pending payout balance is zero across `Snapshot::from_state()`, `Snapshot::apply_to()`, `Draft::pick()`, and `apply_persisted_for_present_players()`.
- Preserved originating stage (`Stage::Tribe`, etc.) through guest `export_handoff_blob()`, `apply_handoff_to_open_store()`, disk save/reload, and guest leave/rejoin without repeated payouts.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `wire/rivals.h`, `rivals_logic.h`, and `rivals.cpp` (`tests/rivals_tests.cpp`, `tests/rivals_equivalence_tests.cpp`, `tests/wire_golden_tests.cpp`, `tests/wire_tests.cpp`); live Wine lab (`rivals_core`, `rivals_history`) deferred to integration pass.
switch: rivals.core (existing master Rivals switch governs Rivals draft payouts and snapshots; no separate payout-stage switch needed)
- Pre-fix FAIL (`build/host/asan-ubsan/rivals_tests` `test_bug2198_guest_continue_draft_payout_source_stage`): 7 failed (`1682 passed, 7 failed`): guest snapshot lost `Stage::Tribe` (`Stage::None`), Continue handoff encoded `255` instead of `Stage::Tribe`, promoted guest accepted a wrong `Stage::Creature` claim for 100 and then paid 0 on the matching `Stage::Tribe` claim.
- Post-fix PASS (`558f4a04`, ASan+UBSan): `rivals_tests: 1697 passed, 0 failed`, `rivals_equivalence_tests: 910 passed, 0 failed`, `wire_golden_tests: 216 golden vectors, 6868 checks passed` (v1 golden unchanged + combined `rivals::Snapshot(tiebreak+payout_stage)` vector), `wire_tests: 156 message kinds, ALL OK`, and `validate_tests` all pass, verifying Tribe draft -> Snapshot -> Guest Continue -> save/reload -> wrong Creature/Cell/Civ claims pay 0 -> matching Tribe claim pays 100 once -> zero balance clears obsolete stage -> leave/rejoin and post-claim reload pay 0 -> v1 reader compatibility and invalid stage-byte rejection.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in `558f4a04` on `fix/l6-race`; verified pre-fix FAIL (7 failed) -> post-fix PASS in `tests/rivals_tests.cpp`, `tests/rivals_equivalence_tests.cpp`, `tests/wire_golden_tests.cpp`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
