---
id: BUG-2192
title: Turning borderless off cannot restore the window after a failed placement snapshot
status: fixed
kind: bug
stage: Tools
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bound
commits: 00b20169
tests: tests/display_fov_tests.cpp, tests/win_tests.cpp
switch: none (borderless placement capture and restore fallback invariant under existing kit.borderless; verified by native and Win32 tests)
signature:
docs:
related: BUG-0865
---

## Report
The co-op Display setting can switch to Off while the actual window remains borderless and monitor-sized. This
needs a failed GetWindowPlacement at the first application followed by working style and position calls.

## Root cause
sporekit/focus.cpp:401-418 stores the snapshot result in have_saved but changes the window and marks applied
even if that result is false. sporekit/display_logic.h:194-206 requires both applied and have_saved for Restore.
The fallback style in focus.cpp:422-430 cannot run in this state. Later maintenance at 437-451 uses the same
condition. The co-op switch reports the desired flag at mods/coop/coop_ui.cpp:2956-2962.

## Fix
Added `skdisp::step_borderless` and `BorderlessState::can_restore()` (tracking verified `have_saved_rect`
alongside `have_saved`) in `sporekit/display_logic.h`, and wired `sporekit/focus.cpp` (`maintain_borderless` and
`borderless_video_mode`). On initial Apply (`!applied`), `GetWindowPlacement` must succeed before any style or
position mutation occurs; on failure, apply is deferred with the window untouched (logging once) so a later retry
captures the unmodified original placement, while subsequent re-applies preserve the original snapshot. On
Restore, if `SetWindowPlacement` fails, fallback restores `saved_style`, `saved_exstyle`, and the verified
`saved_rect` via `SetWindowPos`; if both fail, `applied` and the saved snapshot stay intact for retry.

## Verification
- Pre-fix FAIL (`f4aa880b` + `test_borderless_placement_recovery_bug2192` in `tests/display_fov_tests.cpp` under
  ASan+UBSan+LSan): normal ON/OFF and maximized controls passed, while failing the first placement capture
  mutated the window and left it permanently borderless after turning Off, and failed restore cleared `applied`
  without fallback or retry (`display_fov_tests: 18 FAIL`).
- Post-fix PASS (`00b20169`): `display_fov_tests` passes under ASan+UBSan+LSan across normal multi-monitor
  toggles, failed first placement read -> retry -> re-apply drift -> Off restore (style, exstyle, rect, monitor
  all match original), immediate Off after failed capture across 60 maintenance ticks, maximized style
  preservation, and failed restore fallback + retry recovery. Added real Win32 disposable-window test
  `test_borderless_disposable_window_bug2192` in `tests/win_tests.cpp` (compiled cleanly with `make test-win`,
  0 warnings under `-Werror`). `make -j$(nproc)` and all linters pass.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in 00b20169 on fix/l4-bound; verified with tests/display_fov_tests.cpp (ASan+UBSan+LSan), tests/win_tests.cpp cross-compile (`make test-win`), full Windows cross-build, and repo linters.
- 2026-12-30: released in 0.8.16.
