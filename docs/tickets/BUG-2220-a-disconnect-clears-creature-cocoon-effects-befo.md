---
id: BUG-2220
title: A disconnect clears Creature cocoon effects before deferred teardown can stop them
status: open
kind: bug
stage: Creature
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: cocoon_lifecycle.py (isolated source probe)
signature:
docs:
related: BUG-1714, BUG-1858, BUG-2095
---

## Report
With a live partner glow and shell in the same Creature world, a client disconnect clears both handles without
calling the stop or release operations. A normal Leave in that same world calls both operations for each
effect. The lifecycle residual report is empty on both paths.

## Root cause
mods/coop/session_glue.cpp:1403-1416 routes disconnect through end_session with game_ok=false at 1075-1083.
mods/coop/lifecycle.h:312-320 queues the game-dependent hook and immediately resets registered state. In
mods/coop/cocoon.cpp:287-329 the order -50 release_session_fx needs g_c and g_once, both cleared by reset_all
before the observer runs. Even the deferred remotes_end at session_glue.cpp:1004-1010 has already lost access
to these handles. The ordering on voluntary Leave still works.

## Fix
Open. Detach the release obligations from gameplay state before the reset and take them to a safe callback
that checks mode and world. Preserve exactly-once release for a normal Leave and keep the current skip when
the native world is already gone. Count pending disposal separately from active cocoon state.

## Verification
Compiled the real end_session, registry, Fx checks, cocoon cleanup hooks and state reset. Seeded one active
glow and one shell, kept the same mode and world and supplied counting game calls. After pumping, voluntary
Leave made two stops and two releases. Disconnect made zero of each. Both held and left were empty. The
fixture demonstrates missing calls, not native reference counts or visible effect duration.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
