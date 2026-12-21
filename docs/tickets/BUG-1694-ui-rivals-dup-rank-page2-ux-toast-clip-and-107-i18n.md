---
id: BUG-1694
title: "UI, Rivals & i18n: duplicate #1 race rank, 3rd player & Diplomacy buried on Page 2, F9 preset/button UX & 0 Guest tooltips, wrong Cell noun & DNA cost toast, mid-word/off-screen toast clipping, and 107+ untranslated EN strings"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q full 4h stream) + VOD Cluster Expander 2 full codebase census
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 1c3a1842, c51d194c, 2e1e876c, 5e8d584c
tests: ui_tooltips, ui_privacy_i18n, rivals_core, tests/rivals_tests.cpp, tests/text_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1575, BUG-1584, BUG-1691, BUG-1692, BUG-1693
---

## Report
Rivals scoreboard, F9 UX, toast rendering, and localization cluster verified on `main` (`0.8.6`):
1. **Duplicate `#1` race finish rank (`rivals_logic.h:877-941`, `rivals.cpp:1081-1096, 1291-1305`, VOD `01:19:00`):** `clear_player()` decrements `finished_count` back to `0` if `#1` disconnects/rejoins; `from_editor` misses `kLoad` (`kEdit -> kLoad -> kCell` resets `race`); and `rank == 1` with `!catchup_active` prints `"finished (#1)"` instead of a win.
2. **3rd/4th player (`Borja`) and ALL Player Diplomacy buried on Page 2 (`coop_ui.cpp:104`, `rivals.cpp:1577-1683`, VOD `00:12:36`, `01:16:12`, `03:20:40`):** 9 static lobby config rows sit ABOVE `Прогресс гонки` even during an active stage, slicing Player 3/4 and Diplomacy onto Page 2.
3. **F9 Rivals & Diplomacy UX traps:** (a) Confusing red `"Вражда: DERMOGEN"` right under `"DERMOGEN: Нейтралитет"` (`rivals.cpp:1762-1767`, VOD `02:56:12`); (b) Incoming diplomacy offers have no clear localized F9 prompt, and proposing peace before alliance shows `"Принять мир"` when players expect alliance; (c) Bare `0/4` / `5/4` Civ counter hides total cities (`pr.stat_a`) and doesn't explain capitals are excluded (`rivals.cpp:1667`); (d) Inverted Rivals preset button labels (`rivals.cpp:1580-1595`) vs Settings page, zero hover tooltips for Guests on Rivals page (`coop_ui.cpp:3109, 3221`), `280 px` button clipping on `rivals_button[i]` (`coop_ui.cpp:2899`), stale empty trailing page `4/4` (`00:26:24`), and misleading `"Темп прогресса как в одиночке"` + `"1/N"` wording (`i18n.h:711-715`).
4. **Wrong Cell noun, wrong DNA cost, and raw debug failure toasts:**
   - `vote.cpp:1144`: `"evolves its own creature"` in Cell Stage (missing `kCell` branch).
   - `vote.cpp:862-875` (VOD `01:55:12`): `"your new parts cost 175 DNA"` after spending 1780 DNA because `now = game::dna()` is read AFTER editor return instead of capturing `dna_before_editor` in `open_own_editor()`.
   - `civ_host.cpp:1140-1155, 1531` (VOD `03:06:48`): raw `"no vehicle: no vehicle slot left"` / `g_build_fail` strings sent to player feed.
5. **Toast truncation & off-screen right-edge freeze (`notify.cpp:63-79, 168-188, 213`, `notify_text.h:62-77`, `tooltip_wrap.h:85-98`, VOD `01:02:48`, `01:19:48`, `03:35:12`, `03:35:48`):** Mid-word `fit_ellipsis` chops (`ar...`, `F...`), hard 2-line cap (`kH = 58`), `sui::area` vs `real_area` mismatch, and paused `animate()` leaving cards stuck off the right edge after loads.
6. **107+ untranslated hardcoded English strings** across `rivals.cpp`, `civ_rivals_logic.h:1062-1084` (`Military Nation #1`), `tribe_rivals_logic.h:925`, `cell_rivals.cpp`, `tribe_rivals.cpp`, `civ_rivals.cpp`, `session_glue.cpp`, `settings.cpp:262-265`, `vote.cpp`, `own_progress.cpp`, `dna_ledger.h`, `host_busy.cpp`, `puppets.cpp`, `designs.cpp`, `civ_arrival.cpp`, `civ_host.cpp`, `civ.cpp`, `tribe.cpp`, `spacecoop.cpp`, `social.cpp`, `teamplay.cpp`, `revive.cpp`, and `creations.cpp`.

## Root cause
- See exact locations above across `rivals*.{h,cpp}`, `coop_ui.cpp`, `vote.cpp`, `notify*.{h,cpp}`, `tooltip_wrap.h`, `civ_host.cpp`, and `i18n.h`.

## Fix
- Prevented duplicate `#1` race ranks (`Race::rank1_claimed` in `mods/coop/rivals_logic.h`) and treated `kEdit -> kLoad -> Stage` returns in the same store world as non-reset in `mods/coop/rivals.cpp` (`c51d194c`).
- Reordered active-stage Rivals UI so Draft, pending diplomacy offers, Race Progress (with Civ total-city display), and Player Diplomacy appear on Page 1 (`mods/coop/rivals.cpp`, `tools/tests/coop_rivals_core.py` updated in `5e8d584c`), replaced confusing red `"Hostility"` Neutral rows, widened buttons to 320 px, added safe pager clamping and stage-change Page 1 reset, and enabled whole-row hover tooltips for both Host and Guest (`mods/coop/coop_ui.cpp`, `mods/coop/rivals.h`, `c51d194c`).
- Fixed Cell noun and `g_own_editor_dna_before` DNA cost reporting in `mods/coop/vote.cpp` (`bcf3f675`), implemented word-boundary `fit_ellipsis()` (`mods/coop/tooltip_wrap.h`), 3-line adaptive stall-safe toasts using `real_area()` (`mods/coop/notify.cpp`, `notify_text.h`), and localized 100+ strings across all 5 languages (`mods/coop/i18n.h`, `mods/coop/civ_rivals_logic.h` `format_civ_npc_label_loc()`, `mods/coop/settings.cpp`, `mods/coop/session_glue.cpp`, `1c3a1842` & `c51d194c`).
- Verification scope: New C++ unit tests in `tests/rivals_tests.cpp` (rank non-recycling, 5-language key checks), `tests/text_tests.cpp` (`test_v087_toast_and_ellipsis`), and `tests/civ_rivals_tests.cpp` (RU NPC labels) + `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `ui_tooltips`, `ui_privacy_i18n`; `150122` `rivals_core`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (ui_tooltips, ui_privacy_i18n), out/lab/20261209-150122 (rivals_core).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and VOD Cluster Expander 2 full audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
