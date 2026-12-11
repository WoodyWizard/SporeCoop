---
id: BUG-1760
title: "UI Localization, UTF-8 & Privacy: Mask Join/DNS Errors in Streamer Mode, Localize 49 Missing UI Keys & 6 Subsystems, Fix Live Language Switch, UTF-8 Truncation, F5 Typo, and Share Tooltip"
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
related: BUG-1575, BUG-1692, BUG-1694
---

## Report
Source verification of `mods/coop/{coop_ui.cpp,i18n.h,sreport.cpp,fov.cpp,diag_stats.cpp,diag_sync.cpp,store.cpp,civ.cpp,space_rivals.cpp}` confirmed 6 privacy, localization, UTF-8, and UX bugs:
1. **[HIGH - `UI-04`] Streamer mode (`Hide IP`) leaks raw typed hostname/IP on F9 status line when Join/DNS lookup fails (`mods/coop/coop_ui.cpp:742, 824-825, 1775-1776, 4024`; `mods/coop/net/udp.cpp:164, 196`):**
   - With `Hide IP` enabled (`mask_ip_now() == true`), clicking Join on a mistyped/unresolvable host returns `err = "cannot resolve " + host` (`udp.cpp:164, 196`), which `coop_ui.cpp:825` displays verbatim on `D.status` for 30 s (and async failures display `why` verbatim at `742`).
   - `debug_state()` (`4024`) also outputs unmasked `g_join_line` if `Hide IP` was toggled after connecting, and line `1776` sets `g_hide_ip` redundantly before line `1818` overwrites it with `mask_ip_now()`.
2. **[HIGH - `UI-06`] 49 `coop_ui.cpp` `T(en, ru)` keys missing from `i18n.h::kStrings`, `refresh_rivals()` hardcodes `g_ru`, 5 duplicate keys in `i18n.h`, and wrong `F5` hotkey in all 5 languages (`mods/coop/coop_ui.cpp:775..2037, 2857-2909`; `mods/coop/i18n.h:331-343, 675-682, 741-746`; `mods/coop/civ.cpp:942`; `mods/coop/space_rivals.cpp:660`):**
   - Scripted check on `HEAD` confirmed 49 of 213 unique `T(en, ru)` keys in `coop_ui.cpp` are absent from `i18n.h::kStrings` (falling back to raw English in HU/ES/ZH), including `"Your name: "` vs `"Your name:"`, `"Cannot join: "`, `"Cannot host: "`, `"Connecting to "`, `"Spice in cargo: "`, etc.
   - `refresh_rivals()` (`2857-2909`) branches directly on `g_ru` for Civ specialties, Space philosophy, and stage names, leaving HU/ES/ZH in English.
   - `i18n.h:675-682` (used by `civ.cpp:942` and `space_rivals.cpp:660`) cites `F5` instead of `F9` across all 5 languages.
   - `i18n.h:741, 742, 743, 744, 746` duplicate and shadow earlier entries at `331-343` (`"Declare war"`, `"Propose ally"`, `"Break ally"`, `"Propose peace"`, `"Peace offer from"`).
3. **[HIGH - `UI-07`] Live language switch leaves ~22 static labels, 4 of 5 Lobby column headers, and the Pause Menu report button stuck in the previous language (`mods/coop/coop_ui.cpp:1168-1341, 3045-3055, 3449-3506`):**
   - Only `D.stage_hdr` is stored and refreshed (`3489`); the other 4 Lobby column headers (`Player`, `Colour`, `Ping`, `Ready`, lines `1337-1341`) and 17 static labels across `page_name`, `page_choose`, `page_host`, and `page_join` (`1168-1296`) are discarded after creation.
   - `pause_menu_tick()` (`3045-3048`) returns early if `mine` already exists without updating its `"Report a problem"` caption on `g_lang_rev` change.
4. **[MEDIUM - `UI-08`] Raw byte-offset `std::string::substr()` truncates multi-byte UTF-8 planet and host names mid-character (`mods/coop/coop_ui.cpp:1788-1789, 2167-2168, 2525-2526, 2529`):**
   - `substr(0, 17)`, `substr(0, 13)`, `substr(0, 19)`, and `substr(0, 11)` split 2- or 3-byte UTF-8 sequences in Cyrillic/Chinese/accented names, producing U+FFFD replacement glyphs.
5. **[MEDIUM - `UI-11`] Untranslated user-facing toasts/status/chat messages across 6 files + English-only substring matching (`mods/coop/sreport.cpp:193, 236, 329, 332, 338, 356, 369, 608`; `mods/coop/fov.cpp:222-226`; `mods/coop/diag_stats.cpp:556-557, 581-584`; `mods/coop/diag_sync.cpp:192-197`; `mods/coop/store.cpp:423-427`; `mods/coop/coop_ui.cpp:757, 1921-1929, 2206`):**
   - User-facing strings across all 6 files bypass `i18n::tr()`.
   - `coop_ui.cpp:2206` checks `rl.find("refused")` for red coloring (breaks once localized) and `1921-1929` matches only English `"Hosting on UDP port "` / `" players"` for header abbreviation.
6. **[LOW - `UI-16`] `D.share_btn` hover tooltip is always `"Send your current world save..."` across all 4 button modes (`mods/coop/coop_ui.cpp:2170-2173, 3140-3141`):**
   - `D.share_btn` switches between `"Join Adventure"`, `"Start now"`, `"Continue <planet>"`, and `"Send my world"`, but `tooltip_for("share")` unconditionally returns the `"Send your current world save..."` text.

## Root cause
New UI pages, status strings, and `BUG-1692`/`BUG-1694` patches left older `T()` calls unregistered in `i18n.h`, kept unstored static labels, used byte-length slicing, and missed error-message IP redaction.

## Fix
1. When `mask_ip_now()` is true, redact `addr` / `"cannot resolve <host>"` in `do_join()` and `session_event()`, remove redundant line `1776`, and mask `g_join_line` in `debug_state()`.
2. Add all 49 missing `coop_ui.cpp` keys and the 6-file `UI-11` strings with complete RU/HU/ES/ZH translations to `i18n.h::kStrings`; route `refresh_rivals()` through `i18n::tr()`; remove the 5 duplicate keys (`741-746`); fix `F5` -> `F9` in `i18n.h:675-682`, `civ.cpp:942`, and `space_rivals.cpp:660`.
3. Store all static labels and Lobby column headers in a refreshable list updated in `refresh_static_labels()`, and refresh `mine`'s caption in `pause_menu_tick()` when `g_lang_rev` changes.
4. Replace all 4 raw `substr()` truncations with `utf8::cut_bytes()` or `cut_caption()`.
5. Replace `rl.find("refused")` with an explicit boolean error flag from `sreport`, and build compact host headers language-independently.
6. Branch `tooltip_for("share")` on the active `D.share_btn` mode with localized tooltips.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Add a unit/lint test verifying zero duplicate keys in `i18n.h::kStrings`, zero `coop_ui.cpp` `T(...)` keys missing from `i18n.h`, UTF-8-safe planet/host truncation, and `Hide IP` redaction on DNS/join failures.
- Run `make -j$(nproc) all && make -j$(nproc) test` and `ui_golden` across EN/RU/HU/ES/ZH live language switches.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
