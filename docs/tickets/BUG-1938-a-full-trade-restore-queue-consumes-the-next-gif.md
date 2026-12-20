---
id: BUG-1938
title: A full trade restore queue consumes the next gift without delivering it
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: 65 separate deliveries while restoring the personal hold after BUG-1909
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 18d6d4e4
tests: space_trade_restore_burst, space_trade_restore
switch: space.trade_full_hold
signature:
docs:
related: BUG-1034, BUG-1788, BUG-1909, BUG-1939
---

## Report
With 64 gifts waiting, one additional gift was credited to a temporary copy of the host's hold. Both games lost the charge when personal cargo replaced it.

## Root cause
Failure to queue during receipt or deferred processing fell through to normal delivery. A full main-loop queue could also silently discard an incoming delivery.

## Fix
Send the existing zero-delivery receipt for a gift or sale that cannot be queued. Recheck at the deferred callback. Queued work retains its original world. No inventory mutation occurs on the refusal path.

## Verification
- FAIL in out/lab/20261219-131501. After 65 single-charge gifts, the temporary hold rose from 12 to 13. The original 79 charges ended up as five plus 73.
- PASS in out/lab/20261219-131912. The temporary hold stayed at 12. The sender retained six and the guest finished with 73 after all 64 queued gifts arrived. No pending receipts remained. The 128-entry main-loop limit was not forced separately.

## History
- 2026-12-19: opened, corrected in 18d6d4e4 and verified.
- 2026-12-19: released in 0.8.9.
