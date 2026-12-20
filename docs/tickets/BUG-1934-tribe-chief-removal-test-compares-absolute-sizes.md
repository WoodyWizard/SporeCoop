---
id: BUG-1934
title: Tribe chief removal test compares absolute sizes across independent guest and host models
status: fixed
kind: test
stage: Tribe
reported: 2026-12-19
source: Lab 20261219-131134 after BUG-1856
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: fce9d45b
tests: tribe_chief_removed
switch: none (test assertion only)
signature:
docs:
related: BUG-0911, BUG-1856, BUG-1933
---

## Report
The chief removal test rejected a guest whose chief matched the host's citizen ID and had the expected size relative to its local base.

## Root cause
BUG-1856 removed raw scale replication. Each game now chooses the base appropriate to its local model. The test still compared absolute sizes from different games.

## Fix
Compare both guest chief IDs and the ratios to their saved local bases. Keep the existing host check, verify the debug command actually injected address reuse and retain the separate assertion that the replacement keeps its own scale.

## Verification
- FAIL in `out/lab/20261219-131134/tribe_chief_removed.log`. Chief 1 measured 2.188 on the guest and 2.844 on the host. The two guest ratios were 1.30 and 1.33.
- PASS in `out/dec19b/tribe/chief-guest-replay.log` replaying the recorded ratios through the new assertions. The replay also confirmed rejection of a missing marker, a mismatched citizen ID and a missing base. The script passed Python compilation.

- PASS in out/lab/20261219-131616. Both guest chiefs measured 1.30 against their local bases. The replacement stayed at 2.54, with zero invalid calls and zero game faults.

## History
- 2026-12-19 Reproduced and fixed.
- 2026-12-19: released in 0.8.9.
