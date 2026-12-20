---
id: BUG-1903
title: Cell rejoin drops editor refunds in Own Progress and Rivals
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Native replay of BUG-0351, BUG-1538 and BUG-1771 signed editor results
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 1d8ec057
tests: tests/cell_rivals_tests.cpp
switch: none (the replay runs both versions of the editor setter and packet handlers)
signature:
docs: docs/re/cell.md
related: BUG-0351, BUG-1538, BUG-1771, BUG-1890
---

## Report
A guest who sold starting parts lost the refund after a save reload. Both -40 and -1 are
valid signed editor results. Own Progress skipped the write and Rivals restored the host save's
20 spent DNA. Food and plant totals were correct.

## Root cause
The combined food and DNA setter interpreted every negative value as absent. Rivals also
filtered these values while sending, saving and restoring progress. The game stores signed
editor results at S+0x2C, as documented in `docs/re/cell.md#cell-editor-negative-spent`.

## Fix
Use an optional spend internally so that food-only updates preserve the previous spend.
Keep the four-byte Rivals field, positive values and the legacy 0xFFFFFFFF missing marker.
Encode a refund as a bounded magnitude with the high bit set. Old readers continue to ignore
refunds while reading scale at its existing offset. Refund restoration in Rivals requires both
peers to have the fix.

## Verification
- FAIL on `c3affe61` in `out/dec19/cell/spend-before.log` for signed editor writes and the
  guest-host-guest restore path.
- PASS in `out/dec19/cell/crossing-after.log` for -40, -1, 0 and 20 with separate food-only updates.
  The 20 combinations in `out/dec19/cell/interop.log` compare old and new readers and writers
  against `41a9c0d7`, including the original behavior for mixed versions.
- PASS in the native Cell Rivals suite (374 checks under ASan/UBSan, `out/dec19/cell/test-ack.log`).
  The packet replays use the production handlers with simulated game and transport calls.

## History
- 2026-12-19: Reproduced offline, fixed and covered by regression tests.
- 2026-12-19: released in 0.8.9.
