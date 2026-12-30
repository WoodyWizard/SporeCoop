---
id: BUG-2228
title: The protocol check cannot detect field layout changes in Cell or Civ messages
status: open
kind: test
stage: Tools
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1137, BUG-1999, BUG-2095
---

## Report
The manifest gate reports no version change for edits to production serializers of Cell food and Civ wallets. It
checks the message metadata but has no codec sources registered for either family. This is a test coverage
defect, not evidence that the released sender and receiver disagree.

## Root cause
mods/coop/net/messages.def:106-108 declares empty codec file lists for cell and civ.
tools/msg_manifest.py:114-157 starts from those lists. It sees seven Cell and six Civ messages but none of the
payload writers, including mods/coop/cellsync_host.cpp:79-87 and mods/coop/civ_wallet.cpp:122-130. The check at
Makefile:288 cannot enforce a version decision for these field edits.

## Fix
Open. Move the payload operations to small reusable codecs like wire/shared_res.h, list them in the family
definitions, and test the emitted bytes against previously supported layouts. Include a coverage test for each
family that intentionally serializes in a gameplay file. Avoid locking complete game modules and requiring
protocol bumps for gameplay-only edits.

## Verification
Ran the actual msg_manifest.check on temporary copies. Baseline passed. Changing the first f64 write to f32 in
wire/shared_res.h failed the check as a positive control. The same field width change in civ_wallet.cpp passed.
Changing the Cell acknowledgement from u32 to u16 also passed. Each run changed only one file. Restoring the
file returned to a passing baseline. No claim about unrelated make test targets.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
