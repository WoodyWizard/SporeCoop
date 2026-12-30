---
id: BUG-2229
title: A replacement player can inherit a previous slot warning and miss the stage compatibility notice
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1137, BUG-1878, BUG-2224
---

## Report
The host warns about a stage-specific revision mismatch once for player A. A leaves and B joins in an unaffected
stage with the same mismatch. On entering the affected stage, neither the host's per-player callback nor the
host-generated notice for B runs if B received A's slot. The client can independently warn on a received host
pose.

## Root cause
mods/coop/net/session.cpp:1398-1428 deduplicates the host warning by slot and message family for the whole
session. The peer departure at 779-806 leaves that key intact. Lines 81 and 139 clear the list on a new session.
The host therefore conflates a repeated warning for one connection with a first warning for a different player.
The guest's own path at 1364-1394 is separate.

## Fix
Open. Keep the warned families on the host's peer object, or remove that slot's keys on departure. Preserve
once-per-family reporting for an unchanged connection and the separate client path.

## Verification
Compiled production Session and Connection with the in-memory FakeNet transport and fake clock from
tests/net_tests.cpp. A joined in Creature with a synthetic Space revision mismatch and produced one host
callback at Space entry. Return to Creature, join B, then enter Space again. Slot 2 produced one new callback
and one notice. Reusing vacant slot 1 produced zero of both. No gameplay poses or real sockets were used.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
