---
id: BUG-2216
title: A throwing lifecycle state reset can leave every later transition queued forever
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: dispatch.py (isolated source probe)
signature:
docs:
related: BUG-1141, BUG-1998
---

## Report
If a state owner throws during reset or residual accounting and an outer caller catches that exception, the
dispatcher remains busy. Later session teardown is accepted into a queue that no longer drains. This is a
fault-injection result. The probe does not estimate how often a production owner could throw.

## Root cause
mods/coop/lifecycle.h:245-259 catches observer failures. The state callbacks at 80-86 and held at 65-75 run
outside call_hook from run_event at 309 or 320. fire at 324-340 sets running before dispatch and clears it
only on normal return. pump_game at 361 refuses to run while running is true. The callback signatures do not
enforce noexcept.

## Fix
Open. Restore the running flag on every exit with a scope guard. Define how to handle a failed owner and
whether pending events should resume or be cancelled. Report reset and accounting failures by owner so a
skipped teardown cannot look successful. Exercise the exception boundary independently of native engine
faults.

## Verification
Native C++ test registered a world owner and a later session observer. A throwing ordinary hook was counted
once, the dispatcher recovered and the session hook ran once. Throwing instead in reset or held, catching
externally and disabling injection left running=1, pending=1, faults=0 and zero subsequent session invocations
after fire and pump_game. No engine calls were made.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
