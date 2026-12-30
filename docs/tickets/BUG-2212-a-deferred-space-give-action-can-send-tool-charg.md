---
id: BUG-2212
title: A deferred Space Give action can send tool charges to a different player in the same slot
status: fixed
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-input
commits: 3e789efe
tests: tests/space_tests.cpp
switch: none (unconditional commit-time recipient/slot/session/world validation before deducting tool charges; pre-fix FAIL and post-fix PASS verified in tests/space_tests.cpp under ASan+UBSan)
signature:
docs:
related: BUG-0196, BUG-1953, BUG-1972
---

## Report
In Together, queue Give on the Space page for a partner. Before the click runs, replace that
partner with another player assigned the same slot. The sender can lose the displayed number of
tool charges and the outgoing gift is addressed to the replacement. If the slot stays vacant,
the gift correctly fails without deducting charges.

## Root cause
* `mods/coop/coop_ui.cpp:3413,1943-1952` stores and copies the F9 action for execution outside
  the frame. The Give row in `space_trade.cpp:2843-2854` shows a name but keeps only the item
  key, quantity and numeric slot in the callback. The slot can be reassigned
  (`net/session.cpp:307-317`).
* `partner_here` (665-673) checks current occupancy by ID. `give_tool` (802-840) checks
  permissions and availability, takes charges and writes `K_TOOL` using that slot. No step checks
  whether the displayed recipient still occupies it. The sale guard for BUG-1953 already
  compares the current partner key and world with those shown (846-860, 2884-2890).

## Fix
Added portable `spacetrade::SlotGenerations`, `spacetrade::GiveButton`, `spacetrade::GiveCommitState`,
`validate_give_target()`, and `validate_give_commit()` in `mods/coop/space_trade.h` and wired them into
`mods/coop/space_trade.cpp`. Monotonic per-slot and session incarnations advance on every `kPlayerJoin`,
`kPlayerLeave` (via both `PLAYER_STATE` and synchronous `LIFECYCLE_HOOK("space_trade.slot_gen", ...)`), and
`on_session_end()` (also clearing stale `g_sel_to`). When `rows()` builds a Give button, it captures
`GiveButton` with session generation, world epoch, Rivals mode, slot id, slot generation, `spaceext::kept_key`,
display name, tool key, and quantity. At commit time, `give_tool()` validates trade settings, Space/session
state, solo-save and cargo-restore guards, session/world/slot generation, partner key, display name, mode,
alliance eligibility, and available charges before touching inventory or deducting charges, returning clear
feedback (`the recipient changed, try again` / `the world changed, try again`) on stale targets so both
F9 deferral and `coop.space press <n> defer`/`replay` are protected even when two players share the exact
same display name on Host or Guest.

## Verification
- Pre-fix FAIL (`tests/space_tests.cpp` against the pre-fix `validate_give_target` baseline under
  ASan+UBSan): controls for valid transfer, vacant slot, slot-2 replacement, depleted charges, broken
  alliance, cargo restore, trade disabled, and solo Space save passed, while all 7 stale-target regressions
  failed (same-slot different name, same-slot identical name with new host token, same-slot identical name
  with guest/legacy `n:First` key via `slot_gen`, partner-key change without forget event, session restart,
  Space world epoch change, and Rivals/Together mode flip; 7 FAILED, deducting 5 charges and sending to the
  replacement/stale target).
- Post-fix PASS (`3e789efe`): `build/host/asan-ubsan/space_tests` passes (`space_tests: all passed`) under
  ASan+UBSan+LSan (`detect_leaks=1`) across all 15 deferred Space Give cases (valid transfer, empty slot,
  slot-2 replacement, same-slot different name, same-slot identical name on both host-token and guest/legacy
  views, partner-key mismatch, session restart, world change, mode flip, depleted charges, broken alliance,
  cargo hold restore, trade disabled, and solo Space save) with real `wire::space_trade::Tool` round-trip
  encoding. `make -j$(nproc)` (Windows cross-build with `-Werror`), `labimpact.py --check`, `ratchet_lint.py`,
  `re_lint.py`, `docs_lint.py`, `i18n_audit_check.py --verify`, and `refactor_oracle.py --verify` all pass.
- no-fail-run: unit-tested with ASan+UBSan against the production validation header; live Wine lab controls
  (`space_give_pick`, `give_changed`) pending integration lab pass.

## History
- 2026-12-29: Opened after reproducing a stale Give callback against main c4c41e0d.
- 2026-12-30: Fixed in 3e789efe on fix/l4-input; verified with tests/space_tests.cpp (ASan+UBSan+LSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
