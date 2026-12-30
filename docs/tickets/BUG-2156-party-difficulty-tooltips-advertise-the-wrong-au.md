---
id: BUG-2156
title: Party difficulty tooltips advertise the wrong auto scaling in Adventures
status: fixed
kind: bug
stage: UI
reported: 2026-12-29
source: Local systems review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-lobby
commits: c4c2f2f2
tests: tests/i18n_golden_tests.cpp (test_bug2156_party_difficulty_tooltip_all_locales), tests/party_tests.cpp (scenario_difficulty), tests/text_tests.cpp
signature:
docs:
related: BUG-2076, BUG-1584
---

## Report
The party difficulty tooltip describes one automatic curve for all Together stages, explicitly including
Adventures. A player choosing auto for a four-captain run is shown 200 percent while the Adventure rules select
175 percent.

## Root cause
mods/coop/coop_ui.cpp:3949 resolves the English setting help from settings_core.h:143-145 or the four
translations in i18n.cpp:2942-2947. All present the standard curve. The Adventure branch uses the distinct
intended curve in party_difficulty.h:15-21 and adventure_logic.h:566-579 via adventure.cpp:1359-1366. BUG-2076
documents that distinction.

## Fix
Derived the party difficulty tooltip numbers directly from the production difficulty rules and documented both
ordinary Together stages and active-captain Adventure scaling across all 5 locales (EN, RU, HU, ES, ZH) without
altering gameplay balance or wire-locked `settings_core.h`:

- Added `party::HelpNumbers` and `party::help_numbers()` in `mods/coop/party_difficulty.h` exposing the live
  production numbers from `party::percent(kAuto, 2..4)` (135%, 170%, 200%), `party::scenario_percent(kAuto, 2..4,
  false)` (125%, 150%, 175%), fixed tiers (125%/150%/200%/250%/300%), and solo/Rivals (100%).
- Added `i18n::format_party_difficulty_help(Lang)` and `i18n::setting_help_en()` in `mods/coop/i18n.h` and
  `mods/coop/i18n.cpp`, updated `i18n::setting_help()` so English resolves `"all.party_difficulty"` from
  `format_party_difficulty_help(Lang::En)`, and updated `kSettingsTr[]` for RU, HU, ES, and ZH to state both
  ordinary Together auto scaling (135%/170%/200%) and Adventure auto scaling by active captains (125%/150%/175%),
  fitting cleanly inside the 8-line 590 px HUD tooltip box even with Rivals suffixes.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/i18n_golden_tests.cpp` (`test_bug2156_party_difficulty_tooltip_all_locales`), `tests/party_tests.cpp`, and `tests/text_tests.cpp`, plus `python3 tools/tests/i18n_audit_check.py --verify` and `tools/glyph_lint.py`; live Wine lab (`ui_tooltips`) deferred to integration pass.
switch: none (tooltip copy fix in `i18n::setting_help` and `kSettingsTr`; gameplay difficulty rules in `party_difficulty.h` and `adventure_logic.h` are unchanged)
- Pre-fix FAIL (ASan+UBSan `i18n_golden_tests` before production fix): 10 failures across all 5 locales (`adv_g4 != std::string::npos` and `tip.find(kCaptainPhrase[li]) != std::string::npos` failed in EN, RU, HU, ES, ZH).
- Post-fix PASS (ASan+UBSan): `i18n_golden_tests` ALL OK, `party_tests` ok (0 failures), `text_tests` ALL OK, `i18n_audit_check.py --verify` PASS, `glyph_lint.py` 0 problems; Windows cross-compile `make -j$(nproc)` clean with `-Werror`.
- Adjacent controls verified: `party::scenario_percent` and `adventure::resolve_ga_party_percent_tuned` remain unchanged at 100/125/150/175 for 1..4 captains, solo and Rivals return 100, fixed 200 returns 200 for 2..4 captains, ordinary stages return 100/135/170/200, and every locale matches `i18n::format_party_difficulty_help()` byte-for-byte with zero U+2014 em dashes and zero tooltip truncation.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in `c4c2f2f2` on `fix/l5b-lobby`; verified across all 5 locales with ASan+UBSan tests, i18n audit, glyph lint, and clean Windows cross-build.
- 2026-12-30: released in 0.8.16.
