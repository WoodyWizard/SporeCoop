---
id: BUG-2019
title: i18n: localize LAN browser mode, compat version warning, 15 Rivals tags, shared resource, Civ takeover, disconnect and remaining EN notices
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 6c6ea6b2
tests: tests/text_tests.cpp, win_unit, rivals_presets
switch: none (pure i18n localization)
signature:
docs:
related:
---

## Report
During Russian-locale multiplayer streams and playtests, multiple UI rows and toast notices leaked untranslated English text:
- LAN server browser rows showed canonical English mode prefixes (e.g. `Galaxy menu`, `Creature`) directly from wire `lobby_info`.
- Version mismatch and compatibility refusal/warning toasts from `net::compat` rendered raw English sentences.
- Sixteen Rivals influence and chronicle reason tags (`species impressed`, `trade route`, `allied trade`, `npc alliance`, `npc diplomacy`, `city subjugated`, `alliance gift`, `tribe music`, `tribe conquered`, `tribe allied`, `mission`, `trade`, `gift`, `space`, `allied empires`, `console`) fell back to raw English inside localized toasts.
- Shared food/money cause notices (`shared.cpp`), disconnect/rejection reasons (`session_glue.cpp`), auto-update notices (`autoupdate.cpp`), static relayed `MSG_NOTICE` strings, and Civ/Tribe/Creature notices displayed untranslated English.

## Root cause
Observed in `coop_ui.cpp`, `session_glue.cpp`, `shared.cpp`, `autoupdate.cpp`, and `i18n.h`:
- `coop_ui.cpp` printed `g.info` raw in the LAN browser instead of translating the mode prefix before rendering.
- `session_glue.cpp` passed `net::compat::warn_text` and `cb.compat` strings verbatim to `feed_kind`, only ran bare `i18n::tr` on dynamic disconnect reasons (missing `"rejected: "` and `"cannot resolve "` prefixes and static session errors), and displayed `MSG_NOTICE` payloads on guests without `i18n::tr`.
- `shared.cpp` built `"%s %s %.0f %s (shared)"` with hardcoded English literals; `autoupdate.cpp` concatenated hardcoded English strings without `i18n::tr`.
- `i18n.h` lacked 5-language `kStrings` entries for the 16 Rivals reason tags, disconnect/compat strings, shared resource templates, auto-update notices, Civ Rivals colors/takeovers, and Civ/Tribe/Creature gameplay notices.

## Fix
- `mods/coop/i18n.h`: added 5-language (`EN`, `RU`, `HU`, `ES`, `ZH`) entries for version mismatch/compat warnings, all 16 missing Rivals influence/chronicle reasons, shared food/money templates, disconnect/reject strings and prefixes, auto-update notices/UI, Civ Rivals colors and takeover notices, Civ/CivHost notices, and new Creature/Tribe/Civ gameplay notices.
- `mods/coop/coop_ui.cpp`: added `localize_lan_info()` to translate the mode prefix of `g.info` (splitting on `" - "` when a world name follows) while keeping wire `lobby_info` canonical English.
- `mods/coop/session_glue.cpp`: added `localize_version_warn()`, `localize_compat_text()`, and `localize_disconnect_reason()`, wired them into `handle_player_join`, `cb.old_peer`, `cb.compat`, and `handle_disconnected`, and translated received static `MSG_NOTICE` strings via `i18n::tr` in `handle_notice_message`.
- `mods/coop/shared.cpp`: switched `show_cause()` to the 4 localized food/money earned/spent templates.
- `mods/coop/autoupdate.cpp`: localized `tick()`, `download_line()`, and `ui()` strings via `i18n::tr`.
- `tests/text_tests.cpp`: added 5-language integrity and translation coverage checks for all new keys.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (0.8.8.7/0.8.9) visual verification + host unit suite
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `text_tests` 5-language sweep & missing-key check): PASS
- Live SPORE-lab PASS: `20261222-125529` (`win_unit`), `20261222-130733` (`rivals_presets`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 6c6ea6b2; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
