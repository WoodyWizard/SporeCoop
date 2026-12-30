---
id: BUG-2221
title: Dropping queued mod callbacks at unload leaves owned co-op actions unreleased
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-pump
commits: e9fad46f
tests: tests/pump_tests.cpp
switch: none (SporeKit owned-task ABI and host queue fix; pre-fix FAIL reproduced on d7cc4b05 and post-fix PASS in tests/pump_tests.cpp)
signature:
docs:
related: BUG-0060, BUG-0860, BUG-1023
---

## Report
A queued F9 Space or Rivals action can retain its copied callback and all captured state after a hot
reload drops the queue entry. Each cancellation can leak another allocation. This concerns developer
reloads and test sessions where the game process survives unloading.

## Root cause
mods/coop/coop_ui.cpp:1943-1952 and 1982-1991 allocate a std::function and delete it only inside the
queued callback. Similar adapters appear in mods/coop/civ.cpp:950-952 and npc.cpp:2417-2418.
sdk/include/sporekit.h:138-139 transports a void pointer. sporekit/main.cpp:119-122 captures the pointer
by value. When sporekit/mods.cpp:92-100 removes mod tasks, sporekit/console.cpp:149-154 and task_drop.h
destroy only the host wrapper. It has no owner for the allocation. The old callback correctly never runs.

## Fix
Appended ABI-safe `void (*run_outside_frame_owned)(SkTaskFn fn, SkTaskDestroyFn destroy, void* user)` to
`SkHost` in `sdk/include/sporekit.h` (checked via `sk_host_has`) with a portable C++ helper
`sk_post_outside_frame` and a module-local fallback registry (`SkOwnedTaskRegistry` drained in
`mods/coop/coop.cpp` `on_unload()`) for older `sporekit.dll` hosts. Added move-only RAII `sk::OwnedUser`
and `sk::Task` in `sporekit/task_queue_logic.h` and wired `sporekit/console.cpp`, `sporekit/main.cpp`,
and `sporekit/task_drop.h` so `destroy(user)` runs exactly once outside `g_task_mu` on both normal
execution (including exception unwind) and unload cancellation (including `keep_image`, tasks queued
during `on_unload`, and chained same-mod tasks queued by a destructor) while the mod DLL is still mapped.
Borrowed-pointer and generation-token `run_outside_frame` calls remain unchanged. Updated the F9 Space
and Rivals adapters in `mods/coop/coop_ui.cpp` as well as `mods/coop/civ.cpp:950` and
`mods/coop/npc.cpp:2417` to use `sk_post_outside_frame`.

## Verification
- Pre-fix FAIL (`d7cc4b05`, `frame_queue.py` and `tests/pump_tests.cpp` pre-fix probe under ASan+UBSan):
  normal dispatch control passed (`calls=1`, `retained_captures=0`), while dropping a queued F9 Space
  action at unload failed (`dropped=1`, `action_calls=0`, `retained_captures=1`, `probe.expired()` false).
- Post-fix PASS (`e9fad46f`): `tests/pump_tests.cpp` passes under ASan+UBSan+LSan (`detect_leaks=1`) and
  TSan across normal dispatch, pre-unload drop, `keep_image` drop, post-`on_unload` drop, chained
  same-mod destructor requeue without deadlock, borrowed-pointer / generation-token controls,
  destroy-only tasks, exception unwind, and older-`sporekit.dll` fallback (`offsetof(SkHost,
  run_outside_frame_owned)`). `make -j$(nproc) sporekit coop loader`, `make unit-cpp` (including
  `validate_tests` BUG-0860 and `core_tests` `SkHost` ABI tests), `tools/ratchet_lint.py`, and
  `tools/labimpact.py --check` all pass with 0 warnings/errors.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in e9fad46f on fix/l3-pump; verified with tests/pump_tests.cpp (ASan+UBSan+LSan, TSan), make unit-cpp, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
