---
id: BUG-1885
title: Teamplay, UI Overlays & UX: pack_heal hysteresis, Guide/History overlay cover, shared toast batching, diag frameLimitMS, social fail toast
status: fixed
kind: bug
stage: All
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, menu_diag, creature_social_meter
signature:
docs:
related: BUG-1025
---

## Report
Five UX and polish defects remained across Teamplay, UI overlays, diagnostics, and Creature social notifications in v0.8.8.7:
1. `pack_heal` in `mods/coop/teamplay.cpp` could toggle repeatedly around full HP without hysteresis, and `teamplay::status()` did not reflect individual `kPackHeal` / `kPackRescue` settings.
2. `shown_chain(nullptr)` in `mods/coop/coop.cpp` missed covering modals, and Spore Guide (`0x53C5B392`) and History timeline (`0x8C509D6C` -> `0x54E504CD`) windows did not suppress world overlays or hide/pause active toasts.
3. Repeated shared resource spends/gains in `mods/coop/shared.cpp` spammed separate toasts instead of batching by player and resource.
4. `mods/coop/diag_stats.cpp` misreported `frameLimitMS` when `ms` was between `1` and `9` (`ms < 0 || ms >= 10` instead of `ms != 0`).
5. `mods/coop/social.cpp` showed no distinct lost-social-game toast when `!ok && anim == kFailAnim`, and `mods/coop/i18n.h` lacked the `"off"` translation across 5 languages.

## Root cause
Missing hysteresis latch in `teamplay.cpp`, missing Guide/History window IDs and toast-cover pause hook in `coop.cpp`/`notify.cpp`, unbatched toasts in `shared.cpp`, overly narrow `frameLimitMS` range check in `diag_stats.cpp`, and missing fail-anim message branch in `social.cpp`.

## Fix
- `mods/coop/teamplay.cpp`: added `< 95%` HP hysteresis latch on `pack_heal` (`COOP_FIX("creature.regen_hysteresis", "BUG-1885")`, `LIFECYCLE_STATE`) and gated `teamplay::status()` on individual `kPackHeal`/`kPackRescue` settings.
- `mods/coop/coop.cpp`, `mods/coop/notify.h`, `mods/coop/notify.cpp`: fixed `shown_chain(nullptr)`, added Spore Guide (`0x53C5B392u`) and History (`0x8C509D6Cu` -> `0x54E504CDu`) detection (`COOP_FIX("ui.cover_guide_history", "BUG-1885")`), folded into `ui_or_modal`, and added `notify::set_covered(bool)` to slide/pause toasts while covered.
- `mods/coop/shared.cpp`: added 10 s per-player/resource toast batch accumulator (`COOP_FIX("shared.cause_merge", "BUG-1885")`, `SESSION_STATE`).
- `mods/coop/diag_stats.cpp`: changed `ms < 0 || ms >= 10` to `ms != 0`.
- `mods/coop/social.cpp` & `mods/coop/i18n.h`: added 5-language lost-social-game toast on `!ok && anim == kFailAnim` plus `"off"` localization.

## Verification
- no-fail-run: verified all 5-language i18n/glyph checks, lifecycle/state lints, and live notification/social runs on two instances with 0 faults.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `menu_diag` (`out/lab/20261218-213100`), `creature_social_meter` (`out/lab/20261218-213124`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit/lint tests and live `SPORE-lab` runs.
- 2026-12-19: released in 0.8.9.
