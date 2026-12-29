---
id: BUG-2132
title: Space: splitting one star between restore batches can drop both colonies
status: open
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1151, BUG-2124, BUG-2125, BUG-2126
---

## Report
Two colonies on the same star can block each other during restoration if one is the last planet of a batch and the other is the first of the next. In the model the saved list and layouts shrank from 201 to 199.

## Root cause
HostKeptTransfer::batch_planets slices the immutable list every 200 entries (space_logic.h:3080). GuestRestoreState::step passes only the current input_set to colonize_own (space_logic.h:2937 and space_map.cpp:1160). For a star owned by an NPC in the receiving copy, take_npc_star counts every other tech-5 planet outside that set as an unrelated colony (space_allies.cpp:2680). Each batch sees the other planet as a conflict. Confirmed failures are excluded from the final list and the layout cache is reconciled to it (space_map.cpp:1371).

## Fix
Open. Keep a star together when forming tagged batches, derive batch count and retries from that layout, and retain unresolved records until the conflict is settled. Continue rejecting takeovers with actual unrelated colonies.

## Verification
Start with 201 IDs and layouts. Model two tech-5 planets of the same NPC star that both belong to the guest's prior list. Use the current transfer classes, wire codecs, takeover predicate, layout cache and store serialization with simulated game records. With the pair at one-based positions 199 and 200, two saves retained 201 IDs and layouts. Positions 200 and 201 retained 199. A single legacy batch retained all 201. A third unrelated planet correctly blocked takeover. Verify in a two-instance Space campaign before estimating prevalence.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
