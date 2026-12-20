---
id: BUG-1879
title: Core: guest slow editor load (>30 s) triggers host disconnect timeout without pre-editor long-wait hint
status: fixed
kind: bug
stage: All
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, host_pause_creature, host_pause_tribe, editor_depth
signature:
docs:
related: BUG-1142, BUG-1419, BUG-1420
---

## Report
While `BUG-1419` prevented guests from timing out during a slow host editor load, the symmetric case remained: when a guest's main thread froze for >30 s loading a heavy editor palette, the host saw silence and dropped the guest with a timeout.

## Root cause
`MSG_HOST_BUSY` (type 70) was restricted to `MsgDir::Host` / `Route::Client`, so guests had no wire-compatible channel to signal a pre-editor long wait before their main thread entered an editor load, and the host's peer timeout/stuck-vote logic had no awareness of a guest's active editor load.

## Fix
- `mods/coop/net/messages.def`, `docs/04-netcode.md`, `mods/coop/net/messages.lock`: changed `MSG_HOST_BUSY` (70) to `MsgDir::Any` / `Route::Both` without adding a new wire message ID (preserving backwards compatibility with older hosts that drop unknown directions cleanly).
- `mods/coop/coop_state.h`, `mods/coop/host_busy.cpp`, `mods/coop/vote.cpp`: added `host_busy_guest_editor_wait` (`g_guest_long`, `600 s` cap, `SESSION_STATE` reset) so guests notify the host right before entering an editor and the host extends per-peer silence tolerance and integrates with `vote_kick_stuck`.
- `tests/validate_tests.cpp`: updated `MSG_HOST_BUSY` direction/route manifest assertions.

## Verification
- no-fail-run: verified manifest direction/route checks, `msg_manifest.py check`, `net_tests_asan`, and live host-pause / editor-entry sessions across Creature and Tribe stages with 0 faults.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `host_pause_creature`, `editor_depth` (`out/lab/20261218-213100`), `host_pause_tribe` (`out/lab/20261218-213342`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit tests and live `SPORE-lab` runs.
- 2026-12-19: released in 0.8.9.
