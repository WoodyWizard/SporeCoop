---
id: BUG-2140
title: Store adoption reports success or consumes the source when persistence fails
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1149, BUG-1500, BUG-2115
---

## Report
When the encoded store grows past 8 MiB during coop.store adopt, the ordinary path reports success although the
on-disk owner stays unchanged. The legacy Rivals path does report failure but consumes the source in memory,
blocking a direct retry.

## Root cause
mods/coop/store.cpp:526-548 mutates the live records and feature state before committing. Ordinary adoption
ignores the return of write_now(true) and increments g_adopted even if StoreHost::prepare_write immediately
rejects the new snapshot. Legacy adoption checks the synchronous write but has already moved the source. A
failed save leaves incompatible views of ownership until another save or reload.

## Fix
Open. Stage adoption against a candidate snapshot and publish the feature and live changes only after a
confirmed commit. If staging is impractical, make the change explicitly retryable with the original source and
suppress success until persistence succeeds. Check both ordinary and legacy paths.

## Verification
Exercise the actual STORE_ADOPT_ONLY command and the in-memory fixture from tests/store_tests.cpp, with
StoreHost preparing the write. Give an offline A's record to NewPlayer. Both ordinary and legacy controls
persist with a small store. Fill valid world records to an initial 8388608-byte encoding and repeat. Ordinary
adoption returns 0 and counts one adoption, but the reloaded file still belongs to A. Legacy returns 1 and the
file is preserved. Both paths show NewPlayer in memory and reject retry. A separate simulated synchronous
replacement failure on a small legacy record has the same retry issue. No live filesystem fault was injected.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
