---
id: BUG-1937
title: Rejoining guests can trade tools and spice from the temporary host cargo hold
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Outgoing operations during the BUG-1034 and BUG-1909 restore window
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 7d467435, 18d6d4e4
tests: space_trade_restore_outgoing, space_trade_restore_spice
switch: space.trade_own_hold
signature:
docs:
related: BUG-0678, BUG-1034, BUG-1415, BUG-1909
---

## Report
After rejoining, a guest could spend the temporary copy of the host's cargo. The host received two extra charges, the guest earned a spice export bonus and then got its full original hold back. A direct spice gift also succeeded.

## Root cause
The restore window held incoming deliveries and offer acceptance. The outgoing tool, sale and direct spice commands could still take stock from the temporary hold.

## Fix
Check the same restore state at each outgoing action, including the Rivals offer path. Hide the affected actions while the guest waits for personal stock. Check the command again on click.

## Verification
- FAIL in out/lab/20261219-131501. The temporary hold had 12 charges. The host reached 14 before the guest's real nine returned. The colony also bought a unit. In out/lab/20261219-131714 a direct gift of one spice succeeded.
- PASS in out/lab/20261219-131912. The host stayed at 12, the guest recovered nine with no export bonus and the direct spice command sent zero. An ordinary gift after the restore produced 14 and seven charges with no pending receipt.

## History
- 2026-12-19: opened, corrected in 7d467435, 18d6d4e4 and verified.
- 2026-12-19: released in 0.8.9.
