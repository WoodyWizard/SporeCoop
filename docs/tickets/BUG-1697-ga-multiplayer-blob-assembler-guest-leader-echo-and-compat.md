---
id: BUG-1697
title: "GA 3-4p & Mixed-Version: single BlobAssembler stream corruption, elected Guest leader self-echo, 0.8.6 compat for K_PROPOSE_DELTA/K_DEATH_DELTA, stale Join banner"
status: open
kind: bug
stage: Adventure
reported: 2026-12-09
source: Post-v0.8.7 Static Cluster Audit (Auditor 4 - wire compat, 3-4p & lifecycle)
role: both
versions: 0.8.7
fixed_in:
branch:
commits:
tests: tests/adventure_tests.cpp, tests/adv_editor_tests.cpp
switch: none
signature:
docs:
related: BUG-1653, BUG-1655, BUG-1656, BUG-1673, BUG-1674
---

## Report
Four GA multiplayer correctness and mixed-version compatibility bugs identified during the post-v0.8.7 static cluster audit:
1. **[HIGH - 3-4P `BlobAssembler` CORRUPTION] `mods/coop/adventure_logic.h:1666`, `mods/coop/adv_editor.cpp:196, 2060`:** A single global `g_blob_assembler` resets whenever a chunk arrives with a different `kind` or `seq`, corrupting concurrent 3-4p Shared Editor edits and interleaved `BLOB_RESOURCE` / `BLOB_TERRAFORM` streams. Must key assemblers by `(sender_slot, blob_kind)` with bounded eviction and clear on session/editor exit.
2. **[HIGH - 3-4P GUEST-LEADER SELF-ECHO] `mods/coop/adv_editor.cpp:585, 2004`, `mods/coop/adventure.cpp:578, 3214`:** When an elected Guest leader relays `K_ED_BLOB_CHUNK`, `K_PROP_EVENT`, `K_ABILITY_FX`, or `K_TIME_SYNC`, `send_to_others(except)` ignores `except` on Guest, reflecting the event back to the authoring Guest (double-applying props/FX and resetting editor selection). Must carry/check `origin_slot` (or forward `except` to Host relay) so the author ignores reflected packets.
3. **[HIGH - `0.8.6 <-> 0.8.7` WIRE COMPAT] `mods/coop/adventure.cpp:345, 1156, 1836`:** A `v0.8.7` Guest unconditionally switches to sending `K_PROPOSE_DELTA` (19) and `K_DEATH_DELTA` (21) even when connected to a `v0.8.6` Host, which drops unknown kinds 19 and 21, breaking GA non-combat goals and object deaths in mixed sessions. Must gate on peer support (e.g. `peer_is_v087` via negotiated version `space >= 1.11` or `K_LEADER_INFO` reception) and fall back to `0.8.6` behavior when Host is `0.8.6`.
4. **[MED - STALE BANNER] `mods/coop/adventure.cpp:758`:** `g_host_adv_active` / "Join Adventure" banner is not cleared when the Guest disconnects or leaves the session cleanly.

## Root cause
Shared global stream state and Host-only `except` filtering assumed 2-player Host-led sessions; new GA sub-message kinds lacked peer-version fallback gating.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from post-v0.8.7 static cluster audit.
