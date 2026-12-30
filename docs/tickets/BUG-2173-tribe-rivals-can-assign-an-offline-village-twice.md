---
id: BUG-2173
title: Tribe Rivals can assign an offline village twice after six automatic spawns
status: open
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1580, BUG-1621, BUG-2168
---

## Report
Once the host reaches the automatic NPC formation limit, a new Tribe Rivals player can take the village of a disconnected player if no unreserved village is available. The initial owner's claim stays on record but the new assignment changes the village's food and hut tier. The original player cannot reclaim the occupied village on return.

## Root cause
The leave hook in mods/coop/tribe_rivals.cpp:5492-5507 reserves the village by stable key. The fresh assignment path at 4604-4615 normally marks such villages as taken. At g_auto_form_count >= 6 it retries on the original unfiltered site list. This bypasses the reservation tested in tests/tribe_rivals_tests.cpp:959-970.

The fallback is treated as a fresh takeover at 4631-4640. record_stored_assign updates by player key only (4469-4483), leaving two claims on one village. The food and hut reset then operate on the returning player's village. This path needs no adoption command or failed write.

## Fix
Open. Keep reservations effective when the formation budget runs out. Surface a waiting state when no free village remains. If an explicit transfer is supported, resolve the prior claim before recording a new one and preserve agreed village progress. Add a test for the full picker and takeover path at the budget boundary.

## Verification
An isolated C++ fixture used the production assignment loop from the stored claim lookup through takeover, site matching, food and tier policy and record update. It modeled a host with 40 food, a reserved village 101 with 264 food and tier 2, and no other free site.

- With five automatic formations a newcomer waited and 101 remained unchanged.
- At six the same newcomer received 101, which then had two claim keys, 40 food and tier 0. Matching the old claim while the village was occupied failed.
- At six with an unreserved village 202 the newcomer received 202. The original key returning instead correctly reclaimed 101 and kept its food and tier.

The check supplied the formation counter, site availability and game objects. Verify this state live on a long-running planet with guest churn and an exhausted formation budget.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
