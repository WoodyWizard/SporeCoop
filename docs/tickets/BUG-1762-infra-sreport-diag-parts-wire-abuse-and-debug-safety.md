---
id: BUG-1762
title: "Infra & Diagnostics: Bound parts::g_pending & Localize Toasts, Epoch-Tag sreport WriteJob, Rate-Limit dg::kMark Screenshots, and Harden Debug/Diag Commands"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0467, BUG-0767, BUG-0770, BUG-0780, BUG-1694, BUG-1702
---

## Report
Source verification of `mods/coop/{parts,sreport,diag_sync,debug,audio,terrain_diag,test_view}.cpp` confirmed 4 wire-abuse, lifecycle, and diagnostic safety bugs:
1. **[MEDIUM - `GAME-09`] `parts.cpp`: Unbounded `g_pending` wire memory growth on non-Creature host + untranslated part-found feed toasts (`mods/coop/parts.cpp:214, 256-258, 398-401, 513, 524-580, 590-591`):**
   - `parts::on_message()` (`571-579`) inserts up to 4096 arbitrary keys per `MSG_PARTS` `kKindFound` packet into `std::map<Key, uint8_t> g_pending` with no upper cap. `g_pending` is drained only in `host_tick()`, which runs only when `mode_id() == modes::kCreature && avatar()` (`513`). A guest sending `kKindFound` while the host is in any other stage/menu/editor (or faster than 1 Hz) grows `g_pending` unboundedly until 32-bit OOM.
   - Lines `214, 257, 399-401, 591` emit hardcoded English feed strings (`" found "`, `"a new creature part"`, `"a new cell part"`, `": it is in your editor too"`, `"Your partner"`), bypassing `i18n::tr()`.
2. **[MEDIUM - `UI-12`] `sreport::on_session_end()` leaks in-flight `WriteJob` state across session boundaries, blocking `ask()` and polluting the next session (`mods/coop/sreport.cpp:246-267, 307-313, 334-340, 722-733`):**
   - If the host ends a session while `write_worker` (`g_writing == true`) is writing a report zip and starts a new session, `ask()` (`334-339`) rejects requests with `"Already asking the players: 0 of 0 answered"` (`g_round == nullptr`), and `finish_write()` (`258-266`) subsequently overwrites the new session's `g_ui_line` and posts the old session's completion into the new session's chat log.
3. **[MEDIUM - `UI-13`] Unthrottled `dg::kMark` message allows any guest to flood chat and force continuous disk screenshots on host and all guests (`mods/coop/diag_sync.cpp:168-198, 964-977`):**
   - Any guest spamming `MSG_DIAG` `dg::kMark` causes the host (`964-977`) to unconditionally `broadcast_reliable` to all peers and invoke `log_mark()` -> `report_shot("mark", cap)` (D3D9 backbuffer readback + PNG write to disk) + chat spam on every client with zero rate limiting. Guests also omit `from == 0` validation on `case dg::kMark:`.
4. **[LOW - `UI-18`] Diagnostic & debug command safety defects (`mods/coop/debug.cpp:116-119, 748-773, 1011-1013, 1058, 1142-1168`; `mods/coop/audio.cpp:78-83, 155-160`; `mods/coop/terrain_diag.cpp:251-255`; `mods/coop/test_view.cpp:52, 86-96`):**
   - `debug.cpp`: `coop.cell list` (`748, 764`) omits null/`cap` validation on `data`; `coop.pauses trace` (`117-118`) passes unchecked `H->sym()` to `hook_create`; `coop.dna add` (`1011-1013`) toggles unregistered `dna_pace::g_bypass` without `CALL_GUARD`/RAII; `h_LoadGame` (`1058`) reads `0xB4` bytes without `readable(params, 0xB4)`; `coop.memfind` (`1142-1168`) caps at `0x7FFF0000` (missing 2-4 GB LAA memory) with no race protection.
   - `audio.cpp`: `h_Begin` (`78-83`) walks 96 stack dwords without TEB `StackBase` bounds and hardcodes non-ASLR `0x401000..0x1300000`; `install()` (`155-160`) ignores `hook_create` failure codes; `g_playing` has no size cap.
   - `terrain_diag.cpp:251-255`: walks `bg..en` without `skg::readable(e, 0xAC)`.
   - `test_view.cpp:52, 86-96`: reads `v + 0x170` without `skg::readable(v, 0x174)` and writes a zero rotation matrix when `eye == at` or `f` is parallel to `up`.

## Root cause
Wire handlers for parts and diagnostic marks lacked rate limits/size bounds, `sreport` lacked session-epoch isolation for async write workers, and dev/diag utilities lacked defensive memory/ASLR/SEH guards.

## Fix
1. In `parts.cpp`: cap `g_pending.size() < 1024`, require `mode_id() == modes::kCreature` for `kKindFound`, cap `g_host_set` at 2048, and localize all part-found feed strings through `i18n::tr()` with 5-language entries in `i18n.h`.
2. In `sreport.cpp`: tag `WriteJob` with a monotonic `g_session_epoch` incremented in `on_session_end()`, suppress UI/chat writes in `finish_write()` on epoch mismatch, and return a clear `"Still saving the previous session report"` message when `g_writing && !g_round`.
3. In `diag_sync.cpp`: enforce a per-sender cooldown (e.g., 5 s per `from`, cleared in `sync_on_session_end()`) before relaying or screenshotting `kMark`, and require `from == 0` on guests.
4. Harden `debug.cpp`, `audio.cpp`, `terrain_diag.cpp`, and `test_view.cpp`: register `CALL_GUARD("dna_pace.bypass", dna_pace::g_bypass)` + `callguard::Hold`, add null/`readable()`/`cap` checks, bound `audio.cpp` stack walk to TEB `StackBase` and `H->image_base()` (plus cap `g_playing` and check `hook_create`), and guard degenerate vectors in `test_view.cpp`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Add fuzz/unit tests in `tests/fuzz_decoders.cpp` and `tests/core_tests.cpp` for `parts::on_message` cap, `dg::kMark` rate limiting and guest `from != 0` rejection, and `sreport` cross-session `WriteJob` completion.
- Run `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
