---
id: BUG-2164
title: A returning economic governor cannot reclaim the role one F9 click at a time
status: open
kind: bug
stage: Civ
reported: 2026-12-29
source: Local systems review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1989, BUG-2163
---

## Report
A returning economic governor can remain stuck on none while using the F9 arrows in Civ Together. Wait for the
host response after each click. The right arrow requests military and the left requests religious. The host
refuses both until the old switch cooldown ends, even though it would accept economic immediately.

## Root cause
On join, session_glue.cpp:1476-1481 clears the role. role_logic.h:45-58 restores the last selection for the
cooldown exception, but the current slot still starts at zero. The F9 actions in coop_ui.cpp:1716-1722,1740-1747
call the relative step in coop.cpp:2927. After each rejected step session_glue.cpp:1960-1968 restores the role
to none. From zero neither single step selects role 2. This occurs before any successful reclaim and is distinct
from a mismatched guest timer after success.

## Fix
Open. Provide a direct choice for each role or explicitly restore the previous choice on the host for the same
identity. Retain normal switch cooldowns, and verify that a new user with the same slot has no inherited role.

## Verification
The native two-role simulation used production lobby encoding and extracted handlers. Select economic at 100,
rejoin, then click right at 120 and left at 121, waiting for each response. Both resolved to none. A direct
request for role 2 at 122 succeeded. Military was reachable on one right click and religious on one left click.
Two right clicks after expiry reached economic. No claim is made about rapid clicks before the first reply or
live UI timing.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
