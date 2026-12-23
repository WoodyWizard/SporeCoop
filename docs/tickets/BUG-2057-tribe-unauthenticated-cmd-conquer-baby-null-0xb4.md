---
id: BUG-2057
title: tribe: unauthenticated CMD_CONQUER/BABY, null +0xB4C crash, Outfitter save_end BUG-2005, worldobj GD-56, tool unlocks, and Rivals pen leak
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 062c9bbd
tests: make test
signature:
docs:
related:
---

## Report
CMD_CONQUER let guests instantly fell NPC huts in active play/Rivals and CMD_BABY allowed 0-food babies and infinite +10 bonus_food; TribeRoster_ActivityStatus crashed on null +0xB4C; tribe.cpp save_end() and tribe_epic.cpp epic_save_strip_end()/epic_session_end() kept kTribe mode gates (breaking BUG-2005 in Outfitter); worldobj.cpp bypassed GD-56/ownership/proximity; tribe_buildings.cpp skipped unlock mask checks and Together food costs; tribe_rivals.cpp allowed fake npc_id Chronicle farming while host was in Outfitter; tribe_animals.cpp leaked host pen relations in Tribe Rivals.

## Root cause
Code and binary inspection confirmed [esi+0xB4C] null deref at 0x00CCA564, asymmetric mode_id() checks between save_start and save_end, untrusted packet bit check in tool_acted, missing unlock checks in plan_tool_buy, and unvalidated npc_id in host_in_editor_tribe_rivals.

## Fix
Gated CMD_CONQUER on away window or live nearby combat + capped g_away_pending; verified 10-food payment in CMD_BABY/together_baby_quota_allows; guarded +0xB4C readability/non-null; removed kTribe gates in save_end/epic_save_strip_end/epic_session_end; enforced GD-56, destination radius, server-side kToolPlayer bit, and pickup proximity in worldobj.cpp; enforced unlock mask and Together food cost in plan_tool_buy/tribe_buildings.cpp; tracked g_known_living_npcs and fail-closed GD-41 in tribe_rivals.cpp; gated tribe_animals pen sync with !tribe_rivals::active().

## Verification
PASS: make test (tribe_tests, tribe_rivals_tests including plan_tool_buy unlock/cost tests, ASan/UBSan).
no-fail-run: audit fix verified via unit tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
