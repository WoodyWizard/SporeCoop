---
id: BUG-2156
title: Party difficulty tooltips advertise the wrong auto scaling in Adventures
status: open
kind: bug
stage: UI
reported: 2026-12-29
source: Local systems review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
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
Open. Keep the intended balance. Show the separate Adventure rule and active captain count in all five
languages. Test the displayed numbers against the production difficulty helpers, including the solo and fixed
choices.

## Verification
A portable check called i18n::setting_help with the actual English definition and linked i18n.cpp for RU, HU, ES
and ZH. All five give 135, 170 and 200 percent for two, three and four players. party::percent matches these for
ordinary stages. party::scenario_percent and adventure::resolve_ga_party_percent_tuned agree on 125, 150 and 175
for Adventures. Solo and Rivals returned 100, fixed 200 returned 200 with multiple captains. No UI rendering was
run.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
