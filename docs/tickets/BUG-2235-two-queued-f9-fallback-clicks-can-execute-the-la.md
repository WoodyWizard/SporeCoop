---
id: BUG-2235
title: Two queued F9 fallback clicks can execute the later button twice
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-input
commits: c08b1c85
tests: tests/ui_input_tests.cpp
switch: none (immutable per-click outside-frame request ownership; pre-fix FAIL and post-fix PASS verified in tests/ui_input_tests.cpp under ASan+UBSan)
signature:
docs:
related: BUG-0273, BUG-1962, BUG-2219
---

## Report
Two different F9 buttons clicked under the input lock can invoke the second action twice while losing the
first. This needs both fallback decisions to occur before their outside-frame callbacks run. Neither
widget or action has to change.

## Root cause
mods/coop/coop_ui.cpp:771-796 clears g_locked_btn when its half-second wait ends, then overwrites one
function-local static s_fn. Each queued trampoline reads the same s_fn at execution. A second click is
now accepted before the first callback runs. If the queue is late, even the captured vote generation
belongs to the later action.

## Fix
Replaced the shared static `s_fn` slot and loose locked-click globals in `mods/coop/coop_ui.cpp` with a
portable `coop_ui::LockedClickController` and immutable `coop_ui::LockedClickRequest` in
`mods/coop/coop_ui.h`. Each delayed fallback click now binds its own immutable request (widget, action,
click timestamp, dialog generation, vote generation, recipient caption) and posts it via
`sk_post_outside_frame` for owned destruction on both execution and unload cancellation. Before running
each request, `execute()` rechecks dialog generation, dialog open/root visibility, widget liveness,
visibility, enabled state, vote generation, recipient caption, and late native click delivery. Closing,
rebuilding, resetting, or shutting down the dialog increments `dialog_gen` and retires queued requests.

## Verification
- Pre-fix FAIL (`tests/ui_input_tests.cpp` against the faithful pre-fix `shared_dispatch_fn` baseline under
  ASan+UBSan): immediate drain control passed (`AB`) and wait-window native delivery control passed (`N`),
  while delayed drain of two queued clicks failed (`out == "AB"` failed with `BB`, 8 total failures across
  two-click delayed drain, per-request vote generation, late native suppression, and dialog cancellation).
- Post-fix PASS (`c08b1c85`): `build/host/asan-ubsan/ui_input_tests` passes with 0 failures under
  ASan+UBSan+LSan (`detect_leaks=1`), covering immediate drain (`AB`), delayed drain (`AB`), per-request
  vote generation (`B`), native delivery during wait and late native delivery before drain, dialog close/reopen
  retirement, and click A closing the dialog ahead of queued click B. `make -j$(nproc)` (Windows cross-build
  with `-Werror`), `core_tests`, `labimpact.py --check`, `ratchet_lint.py`, `re_lint.py`, and `docs_lint.py`
  all pass.
- no-fail-run: unit-tested with ASan+UBSan against the production controller; live Wine lab control
  (`window_input_lowfps`) pending integration lab pass.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in c08b1c85 on fix/l4-input; verified with tests/ui_input_tests.cpp (ASan+UBSan+LSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
