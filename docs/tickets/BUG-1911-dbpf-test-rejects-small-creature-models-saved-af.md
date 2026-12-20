---
id: BUG-1911
title: DBPF test rejects small creature models saved after the Cell stage
status: fixed
kind: test
stage: Tools
reported: 2026-12-19
source: Repeated ASan and TSan runs during the 19 December audit
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: e083abd9
tests: tests/net_tests.cpp (test_dbpf)
switch: none (test only)
signature:
docs:
related: BUG-1746
---

## Report
The DBPF test failed under TSan with eight creatures in the lab profile. A normal
native build reproduced the same assertion with the game stopped.

## Root cause
The test assumed every BEM in EditorSaves.package was larger than 1,000 bytes. During
the Cell to Creature transition in out/lab/20261219-124108 a new model appeared with
a stored, declared and decoded size of 876 bytes. Its first eight bytes were
D3 7E 65 48 05 00 00 00. The previous seven creatures were all larger.

## Fix
Check the header length, the full four-byte magic and the declared uncompressed size
when provided. Exercise an 876-byte DBPF round trip even without a lab profile, then
corrupt the magic and truncate the record separately to test both rejection paths.
The production package reader is unchanged.

## Verification
- FAIL in out/dec19/make-test-final.log and out/dec19/dbpf-before.log. The latter ran
  the original net_tests --only test_dbpf against the profile from out/lab/20261219-124108.
- PASS in out/dec19/dbpf-after.log with the same eight creatures and eight names and
  the new synthetic cases. The lab transition itself passed.

## History
- 2026-12-19: opened, corrected in e083abd9 and verified.
- 2026-12-19: released in 0.8.9.
