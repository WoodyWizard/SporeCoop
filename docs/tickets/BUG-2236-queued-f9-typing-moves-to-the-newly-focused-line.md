---
id: BUG-2236
title: Queued F9 typing moves to the newly focused line when edit callbacks are delayed
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-input
commits: 23d318fb
tests: tests/ui_input_tests.cpp
switch: none (per-target locked typing batch ownership and dialog generation validation; pre-fix FAIL and post-fix PASS verified in tests/ui_input_tests.cpp under ASan+UBSan)
signature:
docs:
related: BUG-0482, BUG-0551, BUG-1027
---

## Report
When F9 takes over typing during an input lock, clicking another edit before the outside-frame apply can
move letters from the first edit into the second. This is visible as missing input in one line and an
unexpected prefix in the next.

## Root cause
mods/coop/coop_ui.cpp:915-949 switches g_locked_edit and g_locked_text to the latest click, then appends
characters to a single shared g_typed_queue. The posted task carries no target. Lines 868-884 read the
current widget and consume the entire queue, so the unchanged-text guard compares only the latest widget.
The two edits need not share the same native object.

## Fix
Replaced the shared `g_locked_edit` / `g_locked_text` / `g_typed_queue` globals in `mods/coop/coop_ui.cpp`
with a portable `coop_ui::LockedEditController` and per-operation `coop_ui::LockedEditBatch` in
`mods/coop/coop_ui.h`, dispatched via `sk_post_outside_frame`. Each queued typing batch binds its target
edit widget, dialog generation, and batch id while per-widget expected baseline text is tracked in
`expected_text`. Adjacent characters coalesce only into the tail batch for the same target and dialog
generation (and never past an Enter `0x0D`). Switching focus seals the prior target's batch without
migrating text; returning focus to an earlier edit before drain preserves its pending baseline so delayed
draining matches immediate draining. Dialog close, rebuild, reset, or shutdown increments `dialog_gen` and
clears pending batches; widget destruction or native text takeover drops only that widget's pending work
without touching freed memory or unrelated edits.

## Verification
- Pre-fix FAIL (`tests/ui_input_tests.cpp` against the faithful pre-fix `apply_legacy` baseline under
  ASan+UBSan): immediate drain control passed (`e1="A"`, `e2="B"`), while delayed focus switch, target
  isolation during coalescing, focus return (`E1->E2->E1`), native takeover isolation, and post-Enter
  typing all failed (9 failures total, with `A` migrating into `e2` as `AB`).
- Post-fix PASS (`23d318fb`): `build/host/asan-ubsan/ui_input_tests` passes with 0 failures under
  ASan+UBSan+LSan (`detect_leaks=1`), verifying immediate drain, delayed focus switch (`e1="A"`, `e2="B"`),
  same-target coalescing vs cross-target isolation, focus return (`e1="AC"`, `e2="B"`), dialog close/reopen
  cancellation, heap-freed widget destruction without UAF, per-widget native takeover detection, Enter
  followed by next-frame typing, focus loss outside edits, same-frame split pre/post-click typing, and
  hidden widget cancellation. `make -j$(nproc)` (Windows cross-build with `-Werror`), `text_tests`,
  `labimpact.py --check`, `ratchet_lint.py`, `re_lint.py`, and `docs_lint.py` all pass.
- no-fail-run: unit-tested with ASan+UBSan against the production controller; live Wine lab control
  (`window_input_lowfps`) pending integration lab pass.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 23d318fb on fix/l4-input; verified with tests/ui_input_tests.cpp (ASan+UBSan+LSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
