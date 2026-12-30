---
id: BUG-2169
title: Repeated unconfirmed share saves can send an unchanged older world after retries
status: open
kind: desync
stage: All
reported: 2026-12-29
source: Local review of the world sharing save loop
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0276, BUG-0231, BUG-0332, BUG-2144
---

## Report
On a host with a readable older version of the same planet, four accepted save posts with no confirmation and no newer file can end in a successful share of the old version. If the Tribe stage change has requested a host reload, the host also starts the reload path. The frequency of this sequence in the game is unknown.

## Root cause
mods/coop/world.cpp:967-984 posts a save and records the slot timestamp before completion. The pending share waits up to 10 s (3181-3192, 3211). The no-confirmation freshness check at 3236-3257 only runs while p.saves < 3. The fourth post with identical timestamps falls through to share_now at 3266. An existing readable file can satisfy share_now (1392-1427) without proving a fresh write. The success path then records the peer share and may call host_reload_now at 3287-3295. This differs from the autosave notice in BUG-2144.

## Fix
Open. Separate the freshness requirement from the retry budget. Confirm a new save before sending, including on the final attempt. If the slot is still stale, use the existing failure path, do not record the peer as synchronized and do not trigger a host reload solely for this failed share. Preserve the valid no-box case where a newer save is confirmed.

## Verification
Extracted the pending loop at world.cpp:3095-3302 and used simulated post, timestamp, share and reload callbacks. One guest, settled Tribe, host reload due, old planet version 1, intended version 2. With unchanged slot timestamp and no box, the loop posted four times, retried three times, then selected version 1 at t=43 s. The peer was marked shared, the failure callback count was zero and the host reload callback ran once. Writing version 2 only on the fourth attempt selected version 2 at the same time. Successful first writes with and without a saved box selected version 2 at t=2.5 s and 10 s respectively. This checks the decision to send and reload. No native save, reload or game file was used.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
