---
id: BUG-2160
title: Tribe Together can give a pending birth to the next player in the same slot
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
related: BUG-0422, BUG-0671, BUG-0824, BUG-1345, BUG-2142
---

## Report
In Tribe Together a guest can request a birth, disconnect before the host fallback runs, and have the child assigned to a different player. The replacement receives a child they never requested and, if no payment was observed yet, the fallback charges the shared food pool.

## Root cause
mods/coop/tribe.cpp:3884-3899 and 4316-4353 keep unmatched CMD_BABY requests by player number and position for a four-second pairing window. The player cleanup at 5436-5452 clears the quota refund timer but leaves the birth request intact. Session and world resets clear the queues at 4393-4401, 6927 and 6954. A single player leaving does not run that reset.

The session can allocate the same free number again (net/session.cpp:307-318). At tribe.cpp:4363-4389 the fallback checks only that the number is present and uses it for the birth species, food charge and ownership claim. See also tribe_host.cpp:331 and tribe.cpp:4069-4076.

## Fix
Open. Bind the buyer to an incarnation of the connection or a stable identity. Cancel old pending requests in the per-player reset and account for any payment already received. Cover g_buys and the buyer tag on unmatched g_baby_made entries so a delayed hut effect cannot transfer to an unrelated player.

## Verification
The isolated C++ check used the production request handler, pending queue, four-second fallback, ownership dispatch, slot allocator, presence check, player cleanup and quota calculation. With two adults, room for another member and no matching effect or prior charge, A requested a child at t=10. The host retained a second guest throughout.

At 13.99 seconds no birth occurred. At 14.15 seconds the original buyer still present received the birth and shared food changed from 40 to 30. With the slot left empty there was no birth or debit. When B received A's freed number the same request invoked both birth and claim for B and reduced the pool to 30. A world reset before B's tick cleared the queue and preserved 40.

The game callbacks, roster changes and payment state were simulated. Verify the species, owner and food on a live host with a guest replacement inside the pairing window.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
