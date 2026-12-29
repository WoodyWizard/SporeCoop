---
id: BUG-2141
title: Space: collecting spice in one city can erase fresh production in another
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
related: BUG-0537, BUG-1682, BUG-2128
---

## Report
When a guest collects spice from one city of a shared colony, a different city can lose spice it produced locally after the guest's most recent snapshot. The guest reported zero collected in the affected city. The loss also occurs in the handler used by a second guest.

## Root cause
GuestSpiceState::check_index sends a complete per-city vector when any city was collected, including explicit zero deltas (space_rivals_logic.h:2271-2297). The sender writes a 0xD1 delta extension and read_taken decodes it (space_planets.cpp:382-387,322-331). In apply_taken (space_planets.cpp:288-298), a zero delta fails the positive-delta condition and falls through to the legacy absolute-value branch. A lower stale amount from the guest then overwrites fresh local production. The handler runs on the host and on other guests (738,750).

## Fix
Open. Choose the delta or legacy mode once per message. In a valid tagged vector, a zero deduction must leave a city's current value intact. Keep absolute-value fallback for genuine legacy reports. Cover partial pickups in a multi-city colony and verify both a host and a second guest.

## Verification
Start a synchronized colony with amounts 4 and 1. Collect 3 in the first city only. Before delivery, add 0.125 to the second city on the receiver. The production guest state emitted deltas [3, 0]. The extracted sender, decoder and apply_taken produced [1, 1] on the host and a peer instead of [1, 1.125]. With no new production the control ended at [1, 1]. Collecting 1 from the second city with the same production left 0.125 there. An untagged legacy report retained its original absolute behavior. This used simulated city storage and timing. Live frequency and user-visible rounding remain unverified.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
