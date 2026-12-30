---
id: BUG-2203
title: A species line from the previous campaign can overwrite the next save after kStored
status: open
kind: bug
stage: Tribe, Civ
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1270, BUG-1793, BUG-1867
---

## Report
A guest has different saved designs in campaigns A and B. After switching from A to B in one session, the host
can offer B's correct line, then overwrite it with A's line on the next save without receiving a new row. A
guest retaining an outfit or design from A can also ignore the offered references for B.

## Root cause
mods/coop/species_line.cpp:802-815 resets the offered set on a store change but retains g_rows. host_tick marks
an offer sent at 893-895. That unlocks store_save at 831-846 even if the row belongs to A. On the receiving side
take_row at 1079-1091 accepts B's stored references only when g_own has none. Session reset clears these rows at
1189-1219. BUG-1793 protected a stored row before an offer, leaving this post-offer window.

## Fix
Open. Bind rows and offers to campaign identity. Keep the destination's authoritative references until the guest
confirms a row from this campaign, and invalidate unrelated guest references on a genuine switch. Preserve
designs over same-campaign stage changes and first save.

## Verification
A native fixture used the actual host_tick, take_row, store_save, serial handling and pstore::Store with a mock
roster, packet capture and no disk or game. A had design 101 and B had 202. Before the offer, B retained 202.
The guest with A's references retained 101, whereas a clean guest accepted 202 from the same packet. Saving
after the offer and before any guest reply put 101 in B's store.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
