---
id: BUG-1869
title: Space: badge sync table blocks 4 co-op badges and double-counts 4 others, kAlwaysDeny blocks 14 normal consumables, off-planet colony ops dropped, and guest party difficulty dead code
status: fixed
kind: bug
stage: Space
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, space_badges_rejoin, space_trade
signature:
docs:
related:
---

## Report
In Space Together, 4 co-op badges never synced while 4 others double-counted; 14 normal buyable Space consumables (Anti-Matter Missile, Repair/Energy Packs, AOE Repair, Embassy, Wildlife Sanctuary, Global Mind Erase, Planet Scan, etc.) could not be gifted; guest world-view Sell/Demolish/Destroy Hall reverted when host was off-planet; guest-led Space party difficulty never scaled; 3p/4p K_SELL demand leaked on failed sales.

## Root cause
(1) space_logic.h:901-921 used wrong BadgeManagerEvent IDs vs 0x00FE5440 (blocking 0x07..0x0A, failing to exclude 0x0E/0x19/0x1A/0x1B); (2) space_logic.h:1257-1275 mislabeled 14 buyable Space consumables in kAlwaysDeny[]; (3) spacecoop.cpp:3333-3369 did not call spacemap::sync_colony_cities_now(pid); (4) squadron.cpp:486,2306 kept leftover is_host() guards; (5) space_trade.cpp:973 ignored K_SELL_ACK on third-party observers.

## Fix
Aligned is_syncable_badge_event() in mods/coop/space_logic.h against SporeApp.exe BadgeManagerEvent table (0x00FE5440) and removed 14 normal buyable Space consumables from kAlwaysDeny[]; synced guest off-planet WC_COLONY_OP changes via spacemap::sync_colony_cities_now() in mods/coop/spacecoop.cpp and mods/coop/space_map.cpp; removed leftover is_host() party-difficulty guards in mods/coop/squadron.cpp; and processed K_SELL_ACK demand undo for 3p/4p observers in mods/coop/space_trade.cpp.

## Verification
- no-fail-run: verified directly against SporeApp.exe 0x00FE5440 and tools/tests/binary_truth_check.py on v0.8.8.5 (9901af49).
- PASS make test (incl. space_tests and binary_truth_check.py) and PASS space_badges_rejoin, space_trade in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
