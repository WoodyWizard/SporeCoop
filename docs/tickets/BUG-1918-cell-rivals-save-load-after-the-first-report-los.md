---
id: BUG-1918
title: Cell Rivals save load after the first report loses returning progress
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Native delayed save load replay of BUG-1603 and BUG-1910
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 3663ff69, b74fdb14
tests: tests/cell_rivals_tests.cpp
switch: rivals.cell_rejoin_progress, cell.rivals_food_ack
signature:
docs: docs/re/cell.md
related: BUG-1603, BUG-1889, BUG-1910, BUG-1916
---

## Report
A guest reported before the host save loaded. Loading replaced 100 plant points with 35
and a 40 DNA refund with a 15 DNA charge. At 65 seconds a lower total also replaced the
guest's 250 food on the scoreboard with 100.

## Root cause
The equal-total guard ran once per connection. The 45-second recovery window started at
the first report. A load finishing later delivered its first changed values as ordinary
gameplay, which could also overwrite the stored editor balance.

## Fix
When successive progress reports from a guest carry different world serials, reopen the
restore window and compare the loaded diet and signed spend. Keep the connection's kill
count. Echo the guest serial on restores for updated peers so a delayed response cannot
overwrite another load. Peers without the optional serial retain their earlier behavior.

## Verification
- FAIL on `47644c2e` in `out/dec19b/cell/before.log`. An equal total lost its diet and refund
  after both short and long loads. The long load also lost lower-bar recovery.
- PASS in `out/dec19b/cell/reload.log`. The guest recovered 250 food, 100 plants
  and a 40 DNA refund. Delayed replies after another load did nothing. The prior three kills
  remained three, and a subsequent editor transaction succeeded.
  The 121 native checks exercise production handlers with simulated engine calls and transport.
- PASS in `out/dec19b/cell/test-after.log` with 402 ASan/UBSan checks. Mixed builds passed
  20 cases each against `41a9c0d7` and `47644c2e` in `out/dec19b/cell/interop.log` and
  `out/dec19b/cell/interop_476.log`.

## History
- 2026-12-19: Reproduced offline, fixed and verified.
- 2026-12-19: released in 0.8.9.
