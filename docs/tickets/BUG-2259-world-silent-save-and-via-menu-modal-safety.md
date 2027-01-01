---
id: BUG-2259
title: World: use native silent save 0x0689C9B9 outside Present and guard via-menu exit modal
status: fixed
kind: bug
stage: All
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16 (c292c598)
fixed_in: 0.8.17
branch: fix-0817-effects-world
commits: f1e23e88
tests: tests/core_tests.cpp, tests/store_tests.cpp
switch: world.silent_save
signature:
docs: docs/re/creature.md#creature-silent-save-abi
related: BUG-0846, BUG-1365, BUG-1413, BUG-2144, BUG-2169
---

## Report
1. (W2-41) World-share saves and host autosaves posted the interactive pause-menu save message (`0x1CD20F0`), forcing a 1000 ms game-time pause, blurred `"The game on planet X is saved."` modal dialog, and a 200 ms polling fake-click workaround (`box_task`).
2. (W2-40) When a Guest left a running stage via `via_menu_tick()` (`post_quit_to_menu`, `0x04715068`) to load a new host world, a stuck cinematic or the native exit-to-menu `"is saved."` modal dialog could stall transition to the galaxy menu.

## Root cause
1. `mods/coop/world.cpp` (`save_game`) always posted `kSaveMsg = 0x1CD20F0` via `MessagePost`. Disassembly of `SaveGame_MessageHandler` (`0x00B29960`) and `IMessageManager::MessageSend` (`0x008854A0`) in retail `SporebinEP1/SporeApp.exe` confirms `kSilentSaveMsg = 0x0689C9B9` (`0x00B29E45..0x00B2A200`) runs the same Space planet-context guard, star-record update, `cGamePersistenceManager::SaveGame(name, 1)` (`0x00B29000`, so `savestrip::h_SaveGame` and `store::after_save` run identically), and post-save flush (`0x00B28890`), while skipping the 1000 ms clock, `cGameTimeManager::Pause`, and (at `0x00B2A1B5`, `cmp DWORD PTR [esp+0x44], 0; jne 0xb2a1dd`) skipping `ShowMessageBox` completely whenever `void* data != nullptr`.
2. `via_menu_tick()` posted `0x04715068` without ending a stuck cinematic or arming `g_box_watch_until`, even though `0x04715068` invokes `0x00B638CD` -> `MessageSend(0x0689C9B9, nullptr, nullptr)` which opens the `"is saved."` modal box.

## Fix
- Added `COOP_FIX("world.silent_save", "BUG-2259", g_silent_save_fix, ...)` in `mods/coop/world.cpp` (default `true`; falls back to `0x1CD20F0` + `box_task` when `off` or when `coop.save hold` is requested).
- Scheduled synchronous `IMessageManager::MessageSend(0x0689C9B9, &g_silent_save_token, nullptr)` (vt `+0x14`, 3 args) outside `Present()` via `sk_post_outside_frame`, using a static dummy token with an ABI-verified 4-slot MSVC `IRefCounted`/`Object` vtable (`[scalar_dtor, AddRef, Release, Cast]`).
- Extended `world::SaveReqTracker` in `mods/coop/world.h` to isolate silent vs legacy save channels (`silent` flag, `on_external_handler`, `on_silent_finished`) and added `world::save_confirmed(saved_at, box_seen_at, silent_done_at)`.
- Updated `h_SaveHandler`, `save_busy()`, and `pending_shares_tick()` in `mods/coop/world.cpp` to confirm silent saves from real campaign writes (`g_host_save_writes` + `[self+0x46] == 0`) without waiting for `g_box_seen_at`, while preserving BUG-2144 autosave correlation and BUG-2169 freshness retries on failure.
- Updated `via_menu_tick()` in `mods/coop/world.cpp` to end any stuck cinematic outside `Present()` and arm `g_box_watch_until` before calling `post_quit_to_menu()`.
- Documented the binary-verified `0x0689C9B9` / `MessageSend` ABI in `docs/re/creature.md#creature-silent-save-abi` and added unit tests in `tests/core_tests.cpp`.

## Verification
no-fail-run: observed live in YouTube playthrough audit yZVymRQZivs (W2-41, W2-40) and binary-verified against retail SporeApp.exe (`0x00B29960..0x00B2A200`, `0x008854A0`, `0x00B638BD`); unit tests verified under ASan+UBSan and TSan (`tests/core_tests.cpp`, `tests/store_tests.cpp`), live Wine lab pass deferred to post-merge integration.
- `tests/core_tests.cpp` (ASan+UBSan + TSan): PASS for `world::save_confirmed()` and `world::SaveReqTracker` silent save acceptance, failure cleanup, concurrent manual `0x1CD20F0` channel isolation, external `0x0689C9B9` (`data == nullptr`) isolation, and unhooked fallback.
- `tests/store_tests.cpp` (ASan+UBSan): `store_tests: all passed` (preserving BUG-2144 and BUG-2169 production `pending_shares_tick()` checks).
- `make -j$(nproc) && make test && make test-win`: PASS with 0 errors.

## History
- 2026-12-31: Opened from YouTube playthrough audit (`yZVymRQZivs`, W2-41, W2-40).
- 2026-12-31: Fixed in `f1e23e88` on `fix-0817-effects-world`.
- 2026-12-31: released in 0.8.17.
