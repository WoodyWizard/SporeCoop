---
id: BUG-2234
title: An F9 fallback click follows a reassigned row during the half-second input lock wait
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-input
commits: 34c985b5
tests: tests/ui_input_tests.cpp
switch: none (per-widget logical binding generation for dynamic F9 rows; pre-fix FAIL and post-fix PASS verified in tests/ui_input_tests.cpp under ASan+UBSan)
signature:
docs:
related: BUG-0273, BUG-1962, BUG-1965, BUG-2212
---

## Report
When the game holds its input lock, click an action on a dynamic Space page. If the same visible button
is assigned to a different row on the next refresh, the half-second fallback can invoke the replacement
action. No player has to disconnect. The target changes before the row callback is copied.

## Root cause
mods/coop/coop_ui.cpp:826-836 remembers the widget and its caption. At 771-796 the fallback verifies a
caption only for three fixed lobby buttons and a generation for votes. Space buttons capture a row index
at 1942-1954. Lines 3409-3419 replace actions for that index, and 4623-4628 allow a refresh every 0.25
seconds while the fallback waits 0.5 seconds. Rivals follows the same binding pattern at 1982-1991 and
3592-3604. BUG-2212 involves a gift after action capture and slot reuse, a separate timing window.

## Fix
Added per-widget logical binding generation tracking (`set_binding`, `binding_gen_of`, `reset_bindings`)
and portable page-row identity builders (`compute_row_identities`, `normalize_row_identity_text`) to
`coop_ui::LockedClickController` in `mods/coop/coop_ui.h`, and wired dynamic buttons across Space, Rivals,
Settings, dropdown overlays, LAN/recent server lists, and Lobby action controls in `mods/coop/coop_ui.cpp`.
Every locked click captures the widget's `binding_gen` at initial hit testing and rechecks it both before
scheduling after the 0.5 s wait and before executing outside the frame. Unchanged redraws preserve
`binding_gen` (including 1-second `, MM:SS` contract countdown ticks), while row reassignment (even with an
identical button caption or identical indented child text under a replaced parent row), removal, ABA swaps,
and post-schedule replacements increment `binding_gen` and cancel the stale click.

## Verification
- Pre-fix FAIL (`tests/ui_input_tests.cpp` against `LockedClickController` prior to binding generation under
  ASan+UBSan): unchanged redraw control (`A`) and removed row control (`""`) passed, while reassigned row
  `A -> B` with identical caption `"Choose"`, ABA `A -> B -> A`, and post-schedule replacement before drain
  all failed (3 failures, invoking `"B"` on the reassigned row).
- Post-fix PASS (`34c985b5`): `build/host/asan-ubsan/ui_input_tests` passes with 0 failures under
  ASan+UBSan+LSan (`detect_leaks=1`), covering unchanged redraw (`A`), reassigned row with identical caption
  (`""`), removed row (`""`), ABA swap (`""`), post-schedule replacement before drain (`""`), deliberate new
  click on the replacement row (`B`), indented child rows under a replaced parent offer (`""`), and contract
  countdown `, MM:SS` ticking on the same armada (`Sol`) vs switching planets (`""`). `make -j$(nproc)`
  (Windows cross-build with `-Werror`), `labimpact.py --check`, `ratchet_lint.py`, `re_lint.py`, and
  `docs_lint.py` all pass.
- no-fail-run: unit-tested with ASan+UBSan against the production controller; live Wine lab control
  (`window_input_lowfps`, `give_changed`) pending integration lab pass.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 34c985b5 on fix/l4-input; verified with tests/ui_input_tests.cpp (ASan+UBSan+LSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
