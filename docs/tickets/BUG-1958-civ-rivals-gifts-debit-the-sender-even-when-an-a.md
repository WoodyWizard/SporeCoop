---
id: BUG-1958
title: Civ Rivals gifts debit the sender even when an ally cannot receive the money
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: Gameplay audit following BUG-1904 and BUG-1929
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 31316de2
tests: rivals_civ_gift_limit, tests/civ_rivals_tests.cpp
switch: rivals.civ_gift_limit
signature:
docs:
related: BUG-1904, BUG-1929, BUG-1581
---

## Report
In Civ Rivals, send an alliance gift of 500 Sporebucks or 500 in spice value to
a player with 999999. The sender loses 500 and the receiver gains nothing.

## Root cause
The separate Rivals gift handler checked only the payer's funds. It then debited the
payer in full and clamped the recipient's credit at the Rivals wealth limit. The
relayed guest diplomacy payment used the same clamped credit helper.

## Fix
Reject the transfer before charging or granting influence when the full gift will
not fit. Check again when applying queued guest gifts, including the diplomacy relay.
Omit the F9 gift button if the current balances rule out a gift of 500.

## Verification
- FAIL in out/lab/20261219-135117. The two transfers lowered the host balance from 5000 to 4000 while the ally stayed at 999999.
- PASS in out/lab/20261219-135243. Both gifts were refused with balances unchanged. After making room, the usual gift succeeded and the guest saw the updated treasury. Zero faults.
- PASS in the standalone civ_rivals_tests suite under ASan and UBSan, including exact fit and fractional overflow cases. The lab invoked the same gift requests as the gameplay handler. It did not exercise the F9 rendering or deferred diplomacy path.

## History
- 2026-12-19: reproduced, fixed in 31316de2 and verified in the lab.
- 2026-12-19: released in 0.8.9.
